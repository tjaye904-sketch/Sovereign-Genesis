#include "mission_control_control.hpp"

#include "sovereign_host.hpp"
#include "presence_chat_service.hpp"
#include "../../core/common/principal_id.hpp"
#include "../../core/audit/audit_types.hpp"
#include "../../core/capability/capability_types.hpp"
#include "../../core/identity/identity_types.hpp"
#include "../../core/governance/governance_types.hpp"
#include "../../core/diagnostics/transparency_report.hpp"
#include "../../core/workspace/workspace_blueprints.hpp"
#include <filesystem>
#include <vector>

#include <openssl/crypto.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <variant>
#include <cctype>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <unistd.h>

namespace sovereign::daemon
{
namespace
{
std::string JsonEscape(const std::string& value)
{
    std::string out;
    out.reserve(value.size() + 8);
    for (const unsigned char ch : value)
    {
        switch (ch)
        {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch < 0x20)
                out += ' ';
            else
                out += static_cast<char>(ch);
        }
    }
    return out;
}

std::string Error(const std::string& code)
{
    return "{\"ok\":false,\"error\":\"" + JsonEscape(code) + "\"}";
}

bool ValidCapabilityId(const std::string& value)
{
    return !value.empty() && value.size() <= 128 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-';
        });
}

bool ValidSessionId(std::string_view value)
{
    return value.size() == 32 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return std::isxdigit(ch) != 0;
        });
}

bool DecodeHexString(const std::string& hex, std::string& decoded)
{
    if (hex.empty() || (hex.size() % 2) != 0 ||
        !std::all_of(hex.begin(), hex.end(), [](unsigned char ch) { return std::isxdigit(ch); }))
        return false;
    auto digit = [](unsigned char ch) -> unsigned int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        return ch - 'A' + 10;
    };
    decoded.clear();
    decoded.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2)
        decoded.push_back(static_cast<char>(
            (digit(static_cast<unsigned char>(hex[i])) << 4) |
            digit(static_cast<unsigned char>(hex[i + 1]))));
    return decoded.find('\0') == std::string::npos;
}

bool ParseUnsigned(const std::string& value, std::uint64_t& parsed)
{
    if (value.empty() || !std::all_of(value.begin(), value.end(),
        [](unsigned char ch) { return ch >= '0' && ch <= '9'; }))
        return false;
    try
    {
        std::size_t consumed = 0;
        const auto number = std::stoull(value, &consumed, 10);
        if (consumed != value.size())
            return false;
        parsed = number;
        return true;
    }
    catch (...)
    {
        return false;
    }
}

std::vector<std::string> SplitLines(const std::string& value)
{
    std::vector<std::string> lines;
    std::istringstream input(value);
    std::string line;
    while (std::getline(input, line))
        lines.push_back(line);
    return lines;
}

bool DecodePayloadBlob(const std::string& payload_hex, bool include_task_digest,
    sovereign::workspace_runtime::ExecuteRequest& execute)
{
    std::string decoded;
    if (!DecodeHexString(payload_hex, decoded))
        return false;
    const auto lines = SplitLines(decoded);
    const std::size_t fixed = include_task_digest ? 6 : 5;
    if (lines.size() < fixed)
        return false;
    std::size_t index = 0;
    if (!DecodeHexString(lines[index++], execute.task_id))
        return false;
    if (include_task_digest && !DecodeHexString(lines[index++], execute.task_digest))
        return false;
    if (!DecodeHexString(lines[index++], execute.capability_id) ||
        !DecodeHexString(lines[index++], execute.working_directory_relative))
        return false;
    std::uint64_t timeout = 0;
    std::uint64_t argc = 0;
    if (!ParseUnsigned(lines[index++], timeout) || timeout > UINT32_MAX ||
        !ParseUnsigned(lines[index++], argc) || argc == 0 || argc > 64 ||
        lines.size() != index + argc)
        return false;
    execute.timeout_ms = static_cast<std::uint32_t>(timeout);
    execute.arguments.clear();
    std::size_t total_argument_bytes = 0;
    for (; index < lines.size(); ++index)
    {
        std::string argument;
        if (!DecodeHexString(lines[index], argument) || argument.empty() || argument.size() > 512)
            return false;
        total_argument_bytes += argument.size();
        if (total_argument_bytes > 512)
            return false;
        execute.arguments.push_back(std::move(argument));
    }
    return true;
}

bool DecodeRuntimeContextBlob(const std::string& context_hex,
    sovereign::workspace_runtime::ProviderRequestContext& context)
{
    std::string decoded;
    if (!DecodeHexString(context_hex, decoded))
        return false;
    const auto lines = SplitLines(decoded);
    if (lines.size() != 17)
        return false;
    auto field = [&lines](std::size_t index, std::string& value) {
        return DecodeHexString(lines[index], value);
    };
    std::uint64_t generation = 0, issued = 0, expires = 0;
    if (!field(0, context.request_id) || !field(1, context.idempotency_key) ||
        !field(2, context.core_nonce) || !field(3, context.core_host_id) ||
        !field(4, context.workspace_id_hex) || !field(5, context.workspace_slug) ||
        !field(6, context.substrate) || !field(7, context.runtime_instance_id) ||
        !ParseUnsigned(lines[8], generation) || !field(9, context.image_digest) ||
        !field(10, context.profile_digest) || !field(11, context.policy_digest) ||
        !field(12, context.resource_policy_digest) || !field(13, context.isolation_policy_digest) ||
        !ParseUnsigned(lines[14], issued) || !ParseUnsigned(lines[15], expires) ||
        !field(16, context.request_payload_digest))
        return false;
    context.instance_generation = generation;
    context.issued_at_unix = issued;
    context.expires_at_unix = expires;
    return true;
}


bool DecodeHexBytes(std::string_view hex, std::vector<std::uint8_t>& decoded,
    std::size_t maximum_bytes)
{
    if (hex.empty() || (hex.size() % 2) != 0 ||
        hex.size() > maximum_bytes * 2 ||
        !std::all_of(hex.begin(), hex.end(), [](unsigned char ch) { return std::isxdigit(ch); }))
        return false;
    auto digit = [](unsigned char ch) -> unsigned int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        return ch - 'A' + 10;
    };
    decoded.clear();
    decoded.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2)
        decoded.push_back(static_cast<std::uint8_t>(
            (digit(static_cast<unsigned char>(hex[i])) << 4) |
            digit(static_cast<unsigned char>(hex[i + 1]))));
    return true;
}

struct ByteVectorWiper
{
    std::vector<std::uint8_t>& bytes;
    ~ByteVectorWiper()
    {
        if (!bytes.empty())
            OPENSSL_cleanse(bytes.data(), bytes.size());
    }
};

std::string_view NextToken(std::string_view& input)
{
    while (!input.empty() && std::isspace(static_cast<unsigned char>(input.front())))
        input.remove_prefix(1);
    const auto end = input.find_first_of(" \t\r\n");
    const auto token = input.substr(0, end);
    if (end == std::string_view::npos)
        input = {};
    else
        input.remove_prefix(end);
    return token;
}

bool IsFaceControlOperation(const std::string& operation)
{
    return operation == "camera-capability-check" ||
        operation == "owner-face-enrollment-preflight" ||
        operation == "owner-face-enrollment-challenge" ||
        operation == "owner-face-enrollment-proof" ||
        operation == "owner-face-verification-preflight" ||
        operation == "owner-face-verification-challenge" ||
        operation == "owner-face-verification-proof" ||
        operation == "owner-face-revoke" ||
        operation == "presence-owner-face-bind" ||
        operation == "presence-owner-face-status" ||
        operation == "presence-owner-face-stop";
}

bool IsTrustedDeviceControlOperation(const std::string& operation)
{
    return operation == "owner-trusted-device-enrollment-challenge" ||
        operation == "owner-trusted-device-enrollment-proof" ||
        operation == "owner-trusted-device-verification-challenge" ||
        operation == "owner-trusted-device-verification-proof" ||
        operation == "owner-trusted-device-revoke";
}

std::string HexEncodeBytes(std::string_view bytes)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(bytes.size() * 2);
    for (const unsigned char byte : bytes)
    {
        hex.push_back(digits[byte >> 4U]);
        hex.push_back(digits[byte & 0x0FU]);
    }
    return hex;
}

std::string TrustedDeviceChallengeResponse(
    const sovereign::identity::OwnerTrustedDeviceChallenge& challenge)
{
    const char* purpose =
        challenge.purpose == sovereign::identity::OwnerTrustedDeviceChallengePurpose::Enrollment
        ? "enrollment" : "verification";
    std::ostringstream out;
    out << R"({"ok":true,"challenge_id":")"
        << JsonEscape(challenge.challenge_id)
        << R"(","credential_id":")" << JsonEscape(challenge.credential_id)
        << R"(","owner_principal_id":")" << JsonEscape(challenge.owner_principal_id_hex)
        << R"(","public_key_fingerprint":")" << JsonEscape(challenge.public_key_fingerprint)
        << R"(","nonce":")" << JsonEscape(challenge.nonce_hex)
        << R"(","issued_at":)" << challenge.issued_at_unix_seconds
        << R"(,"expires_at":)" << challenge.expires_at_unix_seconds
        << R"(,"purpose":")" << purpose
        << R"(","signing_payload_hex":")"
        << HexEncodeBytes(challenge.signing_payload) << "\"}";
    return out.str();
}

std::string FaceChallengeResponse(const sovereign::identity::OwnerFaceChallenge& challenge)
{
    std::ostringstream out;
    out << R"({"ok":true,"challenge_id":")"
        << JsonEscape(challenge.challenge_id) << R"(","expires_at":)"
        << challenge.expires_at_unix_seconds << R"(,"actions":[)";
    for (std::size_t i = 0; i < challenge.actions.size(); ++i)
    {
        if (i) out << ',';
        out << static_cast<unsigned int>(challenge.actions[i]);
    }
    out << "]}";
    return out.str();
}

std::uint64_t NowUnixSeconds()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

bool ActiveSession(sovereign::product::SovereignHost& host,
    const std::string& hex, sovereign::identity::Session& session)
{
    if (hex.size() != 32)
        return false;
    sovereign::SessionId id{};
    if (!sovereign::FromHex(hex, id.bytes))
        return false;
    const auto result = host.Identity().ValidateSession(id);
    if (!result.Ok())
        return false;
    session = result.value;
    return true;
}

bool OwnerSession(sovereign::product::SovereignHost& host,
    const sovereign::identity::Session& session)
{
    const auto principal = host.Identity().GetPrincipal(session.principal_id);
    if (!principal.Ok() ||
        principal.value.kind != sovereign::identity::PrincipalKind::Owner ||
        principal.value.status != sovereign::identity::PrincipalStatus::Active)
        return false;
    const auto roles = host.Identity().GetRoles(session.principal_id);
    return roles.Ok() &&
        std::find(roles.value.begin(), roles.value.end(), "owner") != roles.value.end();
}

std::string ListCapabilities(sovereign::product::SovereignHost& host)
{
    auto& registry = host.Capabilities();
    const auto seeded = registry.SeedDefaults();
    if (!seeded.Ok())
        return Error("capability_seed_failed");
    const auto result = registry.List();
    if (!result.Ok())
        return Error("capability_list_failed");

    std::ostringstream out;
    out << "{\"ok\":true,\"capabilities\":[";
    bool first = true;
    for (const auto& capability : result.value)
    {
        if (!first)
            out << ',';
        first = false;
        out << "{\"id\":\"" << JsonEscape(capability.id)
            << "\",\"enabled\":" << (capability.enabled ? "true" : "false")
            << ",\"lock_state\":\""
            << (capability.lock_state == sovereign::capability::CapabilityLockState::Locked
                ? "locked" : "unlocked")
            << "\",\"source\":\"" << JsonEscape(capability.source)
            << "\",\"description\":\"" << JsonEscape(capability.description)
            << "\"}";
    }
    out << "]}";
    return out.str();
}

std::string GateCheck(sovereign::product::SovereignHost& host,
    const std::string& action)
{
    if (action.empty() || action.size() > 256)
        return Error("invalid_action");
    auto decision = (action.rfind("host.", 0) == 0)
        ? host.Gate().Require(action)
        : host.Gate().RequireForAction(action);
    if (!decision.allowed && action.find('.') != std::string::npos)
        decision = host.Gate().Require(action);
    return "{\"ok\":true,\"allowed\":" +
        std::string(decision.allowed ? "true" : "false") +
        ",\"capability_id\":\"" + JsonEscape(decision.capability_id) +
        "\",\"reason\":\"" + JsonEscape(decision.reason) +
        "\",\"lock_state\":\"" +
        (decision.lock_state == sovereign::capability::CapabilityLockState::Locked
            ? "locked" : "unlocked") + "\"}";
}
} // namespace

std::string HandleMissionControlControlRequest(
    const std::string& request, uid_t peer_uid, gid_t peer_gid,
    sovereign::product::SovereignHost& host, PresenceChatService* presence_chat,
    uid_t allowed_face_uid, uid_t allowed_trusted_device_uid)
{
    std::string_view remaining(request);
    const auto operation_token = NextToken(remaining);
    if (operation_token.empty())
        return Error("invalid_request");
    const std::string operation(operation_token);

    const bool service_peer = peer_uid == ::geteuid() && peer_gid == ::getegid();
    const bool allowed_face_peer = allowed_face_uid != static_cast<uid_t>(-1) &&
        peer_uid == allowed_face_uid;
    const bool allowed_trusted_device_peer =
        allowed_trusted_device_uid != static_cast<uid_t>(-1) &&
        peer_uid == allowed_trusted_device_uid;
    const bool face_operation = IsFaceControlOperation(operation);
    const bool trusted_device_operation = IsTrustedDeviceControlOperation(operation);
    if (!service_peer &&
        !(allowed_face_peer && face_operation) &&
        !(allowed_trusted_device_peer && trusted_device_operation))
        return Error("peer_credentials_rejected");
    if (request.size() > 4096 && !face_operation && !trusted_device_operation)
        return Error("request_too_large");


    if (operation == "camera-capability-check")
    {
        if (!NextToken(remaining).empty())
            return Error("unexpected_request_fields");
        return GateCheck(host, "host.camera");
    }

    if (operation == "owner-trusted-device-enrollment-challenge")
    {
        const auto session_token = NextToken(remaining);
        const auto credential_token = NextToken(remaining);
        const auto public_key_hex = NextToken(remaining);
        if (!ValidSessionId(std::string(session_token)) ||
            !ValidCapabilityId(std::string(credential_token)) ||
            credential_token.size() > 64 ||
            public_key_hex.size() != 64 ||
            !NextToken(remaining).empty())
            return Error("invalid_owner_trusted_device_enrollment_challenge");
        if (!host.OwnerTrustedDeviceVerificationReady())
            return Error("owner_trusted_device_provider_unavailable");
        sovereign::identity::Session owner_session{};
        if (!ActiveSession(host, std::string(session_token), owner_session) ||
            !OwnerSession(host, owner_session))
            return Error("authenticated_owner_session_required");
        std::vector<std::uint8_t> public_key;
        ByteVectorWiper public_key_wiper{public_key};
        if (!DecodeHexBytes(public_key_hex, public_key, 32) || public_key.size() != 32)
            return Error("invalid_owner_trusted_device_public_key");
        const auto challenge = host.Identity().BeginOwnerTrustedDeviceEnrollmentChallenge(
            owner_session.id, std::string(credential_token), public_key);
        return challenge.Ok() ? TrustedDeviceChallengeResponse(challenge.value)
            : Error("owner_trusted_device_enrollment_challenge_failed");
    }

    if (operation == "owner-trusted-device-enrollment-proof")
    {
        const auto session_token = NextToken(remaining);
        const auto credential_token = NextToken(remaining);
        const auto challenge_token = NextToken(remaining);
        const auto signature_hex = NextToken(remaining);
        if (!ValidSessionId(std::string(session_token)) ||
            !ValidCapabilityId(std::string(credential_token)) ||
            credential_token.size() > 64 ||
            challenge_token.size() != 32 || signature_hex.size() != 128 ||
            !NextToken(remaining).empty())
            return Error("invalid_owner_trusted_device_enrollment_proof");
        if (!host.OwnerTrustedDeviceVerificationReady())
            return Error("owner_trusted_device_provider_unavailable");
        sovereign::identity::Session owner_session{};
        if (!ActiveSession(host, std::string(session_token), owner_session) ||
            !OwnerSession(host, owner_session))
            return Error("authenticated_owner_session_required");
        std::vector<std::uint8_t> signature;
        ByteVectorWiper signature_wiper{signature};
        if (!DecodeHexBytes(signature_hex, signature, 64) || signature.size() != 64)
            return Error("invalid_owner_trusted_device_signature");
        const sovereign::identity::OwnerVerificationRequest enrollment_request{
            std::string(credential_token), std::string(challenge_token), signature};
        const auto enrolled = host.Identity().EnrollOwnerTrustedDevice(
            owner_session.id, enrollment_request);
        return enrolled.Ok() ? R"({"ok":true,"enrolled":true})"
            : Error("owner_trusted_device_enrollment_failed");
    }

    if (operation == "owner-trusted-device-verification-challenge")
    {
        const auto credential_token = NextToken(remaining);
        if (!ValidCapabilityId(std::string(credential_token)) ||
            credential_token.size() > 64 || !NextToken(remaining).empty())
            return Error("invalid_owner_trusted_device_verification_challenge");
        if (!host.OwnerTrustedDeviceVerificationReady())
            return Error("owner_trusted_device_provider_unavailable");
        const auto challenge = host.Identity().BeginOwnerTrustedDeviceVerificationChallenge(
            std::string(credential_token));
        return challenge.Ok() ? TrustedDeviceChallengeResponse(challenge.value)
            : Error("owner_trusted_device_verification_challenge_failed");
    }

    if (operation == "owner-trusted-device-verification-proof")
    {
        const auto credential_token = NextToken(remaining);
        const auto challenge_token = NextToken(remaining);
        const auto signature_hex = NextToken(remaining);
        if (!ValidCapabilityId(std::string(credential_token)) ||
            credential_token.size() > 64 || challenge_token.size() != 32 ||
            signature_hex.size() != 128 || !NextToken(remaining).empty())
            return Error("invalid_owner_trusted_device_verification_proof");
        if (!host.OwnerTrustedDeviceVerificationReady())
            return Error("owner_trusted_device_provider_unavailable");
        std::vector<std::uint8_t> signature;
        ByteVectorWiper signature_wiper{signature};
        if (!DecodeHexBytes(signature_hex, signature, 64) || signature.size() != 64)
            return Error("invalid_owner_trusted_device_signature");
        const sovereign::identity::OwnerVerificationRequest verification_request{
            std::string(credential_token), std::string(challenge_token), signature};
        const auto session = host.Identity().AuthenticateOwnerWithMethod(
            sovereign::identity::OwnerVerificationMethod::TrustedDevice, verification_request);
        if (!session.Ok())
            return Error("owner_trusted_device_verification_failed");
        std::string response = R"({"ok":true,"session_id":")";
        response += sovereign::ToHex(session.value.id.bytes);
        response += R"(","expires_at":)";
        response += std::to_string(session.value.expires_unix_seconds);
        response.push_back('}');
        return response;
    }

    if (operation == "owner-trusted-device-revoke")
    {
        const auto session_token = NextToken(remaining);
        const auto credential_token = NextToken(remaining);
        if (!ValidSessionId(std::string(session_token)) ||
            !ValidCapabilityId(std::string(credential_token)) ||
            credential_token.size() > 64 || !NextToken(remaining).empty())
            return Error("invalid_owner_trusted_device_revoke");
        if (!host.OwnerTrustedDeviceVerificationReady())
            return Error("owner_trusted_device_provider_unavailable");
        sovereign::identity::Session owner_session{};
        if (!ActiveSession(host, std::string(session_token), owner_session) ||
            !OwnerSession(host, owner_session))
            return Error("authenticated_owner_session_required");
        const auto revoked = host.Identity().RevokeOwnerTrustedDeviceCredential(
            owner_session.id, std::string(credential_token));
        return revoked.Ok() ? R"({"ok":true,"revoked":true})"
            : Error("owner_trusted_device_revocation_failed");
    }

    if (operation == "owner-face-enrollment-preflight")
    {
        const auto session_token = NextToken(remaining);
        const auto credential_token = NextToken(remaining);
        if (session_token.empty() || credential_token.empty() ||
            credential_token.size() > 64 ||
            !std::all_of(credential_token.begin(), credential_token.end(), [](unsigned char ch) {
                return std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-';
            }) ||
            !NextToken(remaining).empty())
            return Error("invalid_owner_face_enrollment_preflight");
        if (!host.OwnerFaceVerificationReady())
            return Error("owner_face_provider_unavailable");
        if (!host.Gate().Require("host.camera").allowed)
            return Error("camera_capability_denied");
        sovereign::identity::Session owner_session{};
        if (!ActiveSession(host, std::string(session_token), owner_session) ||
            !OwnerSession(host, owner_session))
            return Error("authenticated_owner_session_required");
        return "{\"ok\":true,\"preflight\":true}";
    }

    if (operation == "owner-face-enrollment-challenge")
    {
        const auto session_token = NextToken(remaining);
        const auto credential_token = NextToken(remaining);
        if (session_token.empty() || credential_token.empty() || !NextToken(remaining).empty())
            return Error("invalid_owner_face_enrollment_challenge");
        if (!host.OwnerFaceVerificationReady())
            return Error("owner_face_provider_unavailable");
        if (!host.Gate().Require("host.camera").allowed)
            return Error("camera_capability_denied");
        sovereign::identity::Session owner_session{};
        if (!ActiveSession(host, std::string(session_token), owner_session) ||
            !OwnerSession(host, owner_session))
            return Error("authenticated_owner_session_required");
        const auto challenge = host.Identity().BeginOwnerFaceEnrollmentChallenge(
            owner_session.id, std::string(credential_token));
        return challenge.Ok() ? FaceChallengeResponse(challenge.value)
                              : Error("owner_face_enrollment_challenge_failed");
    }

    if (operation == "owner-face-enrollment-proof")
    {
        const auto session_token = NextToken(remaining);
        const auto credential_token = NextToken(remaining);
        const auto challenge_token = NextToken(remaining);
        const auto proof_hex = NextToken(remaining);
        if (session_token.empty() || credential_token.empty() || challenge_token.empty() ||
            proof_hex.empty() || !NextToken(remaining).empty() ||
            proof_hex.size() > 8 * 1024 * 1024)
            return Error("invalid_owner_face_enrollment_proof");
        if (!host.OwnerFaceVerificationReady())
            return Error("owner_face_provider_unavailable");
        if (!host.Gate().Require("host.camera").allowed)
            return Error("camera_capability_denied");
        sovereign::identity::Session owner_session{};
        if (!ActiveSession(host, std::string(session_token), owner_session) ||
            !OwnerSession(host, owner_session))
            return Error("authenticated_owner_session_required");
        std::vector<std::uint8_t> proof;
        ByteVectorWiper proof_wiper{proof};
        if (!DecodeHexBytes(proof_hex, proof, 5 * 1024 * 1024))
            return Error("invalid_owner_face_proof_encoding");
        // OwnerVerificationRequest holds a non-owning span; proof_wiper owns
        // and cleanses the bytes after the synchronous Core call returns.
        sovereign::identity::OwnerVerificationRequest verification_request{
            std::string(credential_token), std::string(challenge_token), proof};
        const auto enrolled = host.Identity().EnrollOwnerFace(
            owner_session.id, verification_request);
        return enrolled.Ok() ? "{\"ok\":true,\"enrolled\":true}"
                             : Error("owner_face_enrollment_failed");
    }

    if (operation == "owner-face-verification-preflight")
    {
        const auto credential_id = NextToken(remaining);
        if (credential_id.empty() || !NextToken(remaining).empty())
            return Error("invalid_owner_face_verification_preflight_request");
        if (!host.Gate().Require("host.camera").allowed)
            return Error("camera_capability_denied");
        const auto ready = host.Identity().CheckOwnerFaceVerificationCredential(
            std::string(credential_id));
        if (!ready.Ok())
            return Error("owner_face_verification_not_ready");
        return R"({"ok":true,"ready":true})";
    }

    if (operation == "owner-face-verification-challenge")
    {
        const auto credential_token = NextToken(remaining);
        if (credential_token.empty() || !NextToken(remaining).empty())
            return Error("invalid_owner_face_verification_challenge");
        if (!host.OwnerFaceVerificationReady())
            return Error("owner_face_provider_unavailable");
        if (!host.Gate().Require("host.camera").allowed)
            return Error("camera_capability_denied");
        const auto challenge = host.Identity().BeginOwnerFaceVerificationChallenge(
            std::string(credential_token));
        return challenge.Ok() ? FaceChallengeResponse(challenge.value)
                              : Error("owner_face_verification_unavailable");
    }

    if (operation == "owner-face-verification-proof")
    {
        const auto credential_token = NextToken(remaining);
        const auto challenge_token = NextToken(remaining);
        const auto proof_hex = NextToken(remaining);
        if (credential_token.empty() || challenge_token.empty() || proof_hex.empty() ||
            !NextToken(remaining).empty() || proof_hex.size() > 8 * 1024 * 1024)
            return Error("invalid_owner_face_verification_proof");
        if (!host.OwnerFaceVerificationReady())
            return Error("owner_face_provider_unavailable");
        if (!host.Gate().Require("host.camera").allowed)
            return Error("camera_capability_denied");
        std::vector<std::uint8_t> proof;
        ByteVectorWiper proof_wiper{proof};
        if (!DecodeHexBytes(proof_hex, proof, 5 * 1024 * 1024))
            return Error("invalid_owner_face_proof_encoding");
        // OwnerVerificationRequest holds a non-owning span; proof_wiper owns
        // and cleanses the bytes after the synchronous Core call returns.
        sovereign::identity::OwnerVerificationRequest verification_request{
            std::string(credential_token), std::string(challenge_token), proof};
        const auto session = host.Identity().AuthenticateOwnerWithMethod(
            sovereign::identity::OwnerVerificationMethod::LocalFace, verification_request);
        if (!session.Ok())
            return Error("owner_face_verification_failed");
        std::ostringstream out;
        out << "{\"ok\":true,\"session_id\":\""
            << sovereign::ToHex(session.value.id.bytes)
            << "\",\"expires_at\":" << session.value.expires_unix_seconds << "}";
        return out.str();
    }

    if (operation == "owner-face-revoke")
    {
        const auto session_token = NextToken(remaining);
        const auto credential_token = NextToken(remaining);
        if (session_token.empty() || credential_token.empty() || !NextToken(remaining).empty())
            return Error("invalid_owner_face_revoke_request");
        if (!host.OwnerFaceVerificationReady())
            return Error("owner_face_provider_unavailable");
        sovereign::identity::Session owner_session{};
        if (!ActiveSession(host, std::string(session_token), owner_session) ||
            !OwnerSession(host, owner_session))
            return Error("authenticated_owner_session_required");
        const auto revoked = host.Identity().RevokeOwnerFaceCredential(
            owner_session.id, std::string(credential_token));
        return revoked.Ok() ? "{\"ok\":true,\"revoked\":true}"
                            : Error("owner_face_revocation_failed");
    }

    std::istringstream input(request);
    std::string ignored_operation;
    input >> ignored_operation;
    if (operation == "presence-chat")
    {
        std::string prompt_hex, extra, prompt;
        if (!(input >> prompt_hex) || (input >> extra) || prompt_hex.size() > 3600 ||
            !DecodeHexString(prompt_hex, prompt) || prompt.size() > 1800)
            return Error("invalid_presence_chat_request");
        if (presence_chat == nullptr)
            return Error("presence_chat_unavailable");
        return presence_chat->Submit(prompt);
    }

    if (operation == "presence-chat-result")
    {
        std::string job_id, extra;
        if (!(input >> job_id) || (input >> extra))
            return Error("invalid_presence_chat_result_request");
        if (presence_chat == nullptr)
            return Error("presence_chat_unavailable");
        return presence_chat->Poll(job_id);
    }

    if (operation == "presence-visual-preflight")
    {
        std::string extra;
        if (input >> extra)
            return Error("invalid_presence_visual_preflight_request");
        if (presence_chat == nullptr)
            return Error("presence_chat_unavailable");
        return presence_chat->CheckVisualPresenceCapability();
    }

    if (operation == "presence-owner-face-bind")
    {
        const auto session_token = NextToken(remaining);
        if (session_token.empty() || !NextToken(remaining).empty() ||
            !ValidSessionId(session_token))
            return Error("invalid_owner_face_presence_bind_request");
        if (presence_chat == nullptr)
            return Error("presence_chat_unavailable");
        return presence_chat->BindOwnerFacePresenceSession(std::string(session_token));
    }

    if (operation == "presence-owner-face-stop")
    {
        if (!NextToken(remaining).empty())
            return Error("invalid_owner_face_presence_stop_request");
        if (presence_chat == nullptr)
            return Error("presence_chat_unavailable");
        return presence_chat->SetVisualPresenceEnabled(false, false);
    }

    if (operation == "presence-owner-face-status")
    {
        if (!NextToken(remaining).empty())
            return Error("invalid_owner_face_presence_status_request");
        if (presence_chat == nullptr)
            return Error("presence_chat_unavailable");
        return presence_chat->CheckOwnerFacePresence();
    }

    if (operation == "presence-visual-enable")
    {
        std::string enabled_token, permission_token, extra;
        if (!(input >> enabled_token >> permission_token) || (input >> extra))
            return Error("invalid_presence_visual_enable_request");
        const bool enabled = enabled_token == "on" || enabled_token == "true";
        if (!enabled && enabled_token != "off" && enabled_token != "false")
            return Error("invalid_presence_visual_enable_state");
        const bool permission = permission_token == "true";
        if (!permission && permission_token != "false")
            return Error("invalid_presence_camera_permission_state");
        if (presence_chat == nullptr)
            return Error("presence_chat_unavailable");
        return presence_chat->SetVisualPresenceEnabled(enabled, permission);
    }

    if (operation == "presence-visual-activity")
    {
        std::string detected_token, extra;
        if (!(input >> detected_token) || (input >> extra))
            return Error("invalid_presence_visual_activity_request");
        const bool detected = detected_token == "true";
        if (!detected && detected_token != "false")
            return Error("invalid_presence_visual_activity_state");
        if (presence_chat == nullptr)
            return Error("presence_chat_unavailable");
        return presence_chat->SubmitVisualActivityGreeting(detected);
    }

    if (operation == "capability-list")
    {
        std::string extra;
        if (input >> extra)
            return Error("unexpected_request_fields");
        return ListCapabilities(host);
    }

    if (operation == "gate-check")
    {
        std::string action, extra;
        if (!(input >> action) || (input >> extra))
            return Error("invalid_gate_check_request");
        return GateCheck(host, action);
    }

    if (operation == "desktop-status")
    {
        std::string extra;
        if (input >> extra)
            return Error("unexpected_request_fields");
        const auto status = host.ApiGateway().GetDesktopStatus(10);
        std::ostringstream out;
        out << "{\"ok\":true,\"mode\":\"" << JsonEscape(status.mode)
            << "\",\"has_display\":" << (status.has_display ? "true" : "false")
            << ",\"computer_use_enabled\":" << (status.computer_use_enabled ? "true" : "false")
            << ",\"active_purpose_id\":\"" << JsonEscape(status.active_purpose_id)
            << "\",\"pending_decisions\":" << status.pending_decisions
            << ",\"evidence_files\":" << status.evidence_files
            << ",\"recent_audit_count\":" << status.recent_audit_events.size() << "}";
        return out.str();
    }

    if (operation == "federation-status")
    {
        std::string extra;
        if (input >> extra)
            return Error("unexpected_request_fields");
        const auto nodes = host.Nodes().List();
        if (!nodes.Ok())
            return Error("node_list_failed");
        std::ostringstream out;
        out << "{\"ok\":true,\"nodes\":[";
        for (std::size_t i = 0; i < nodes.value.size(); ++i)
        {
            if (i) out << ',';
            const auto& node = nodes.value[i];
            std::ostringstream line;
            line << "name=" << node.name << " kind="
                 << sovereign::node::KindName(node.kind) << " health="
                 << sovereign::node::HealthName(node.health) << " ws="
                 << node.workspace_name << " caps=" << node.capabilities.size();
            out << "\"" << JsonEscape(line.str()) << "\"";
        }
        out << "],\"count\":" << nodes.value.size() << "}";
        return out.str();
    }

    if (operation == "fleet-discover")
    {
        std::string session_hex, extra;
        if (!(input >> session_hex) || (input >> extra))
            return Error("authenticated_owner_session_required");
        sovereign::identity::Session session{};
        if (!ActiveSession(host, session_hex, session) || !OwnerSession(host, session))
            return Error("authenticated_owner_session_required");

        sovereign::audit::AuditEntry audit;
        audit.category = "federation";
        audit.action = "fleet.discover_requested";
        audit.actor = session.principal_id;
        audit.detail = "scope=default authority=none_unenrolled";
        if (!host.Audit().Append(audit).Ok())
            return Error("fleet_discovery_audit_unavailable");

        const auto candidates = host.Nodes().DiscoverCandidates({});
        audit.action = "fleet.discover_completed";
        audit.subject = "candidates=" + std::to_string(candidates.size());
        if (!host.Audit().Append(audit).Ok())
            return Error("fleet_discovery_result_audit_failed");
        std::ostringstream out;
        out << "{\"ok\":true,\"discovered\":" << candidates.size()
            << ",\"authority\":\"none_unenrolled\",\"candidates\":[";
        for (std::size_t i = 0; i < candidates.size(); ++i)
        {
            if (i) out << ',';
            const auto& candidate = candidates[i];
            out << "{\"name\":\"" << JsonEscape(candidate.name)
                << "\",\"endpoint\":\"" << JsonEscape(candidate.endpoint)
                << "\",\"role_hint\":\"" << JsonEscape(candidate.role_hint)
                << "\",\"cores\":" << candidate.cpu_cores
                << ",\"ram_mb\":" << candidate.ram_mb
                << ",\"staged\":" << (candidate.staged ? "true" : "false") << "}";
        }
        out << "]}";
        return out.str();
    }

    if (operation == "fleet-status")
    {
        std::string extra;
        if (input >> extra)
            return Error("unexpected_request_fields");
        const auto fleet = host.Nodes().GetFleetSummary();
        std::ostringstream out;
        out << "{\"ok\":true,\"total_nodes\":" << fleet.total_nodes
            << ",\"healthy_nodes\":" << fleet.healthy_nodes
            << ",\"bound_workspaces\":" << fleet.bound_workspaces
            << ",\"target_capacity\":" << fleet.target_capacity << "}";
        return out.str();
    }

    if (operation == "audit-category")
    {
        std::string category, extra;
        if (!(input >> category) || (input >> extra) ||
            category.empty() || category.size() > 64 ||
            !std::all_of(category.begin(), category.end(), [](unsigned char ch) {
                return std::isalnum(ch) || ch == '_' || ch == '-';
            }))
            return Error("invalid_audit_category");
        const auto events = host.Audit().ListByCategory(category, 50);
        if (!events.Ok())
            return Error("audit_list_failed");
        std::ostringstream out;
        out << "{\"ok\":true,\"events\":[";
        for (std::size_t i = 0; i < events.value.size(); ++i)
        {
            if (i) out << ',';
            const auto& event = events.value[i];
            std::ostringstream line;
            line << event.unix_seconds << ' ' << event.category << ' '
                 << event.action << ' ' << event.subject << ' ' << event.detail;
            out << "\"" << JsonEscape(line.str()) << "\"";
        }
        out << "],\"count\":" << events.value.size() << "}";
        return out.str();
    }

    if (operation == "purpose-list")
    {
        std::string extra;
        if (input >> extra)
            return Error("unexpected_request_fields");
        const auto& packs = host.Purpose().BuiltinPacks();
        std::ostringstream out;
        out << "{\"ok\":true,\"purposes\":[";
        for (std::size_t i = 0; i < packs.size(); ++i)
        {
            if (i) out << ',';
            std::ostringstream line;
            line << packs[i].id << " | " << packs[i].description
                 << " | risk=" << static_cast<int>(packs[i].risk);
            out << "\"" << JsonEscape(line.str()) << "\"";
        }
        out << "],\"count\":" << packs.size() << "}";
        return out.str();
    }

    if (operation == "doctor-status")
    {
        std::string extra;
        if (input >> extra)
            return Error("unexpected_request_fields");
        sovereign::diagnostics::TransparencyService diagnostics(host);
        const auto report = diagnostics.RunDoctor(false);
        std::ostringstream out;
        out << "{\"ok\":true,\"all_ok\":" << (report.all_ok ? "true" : "false")
            << ",\"passed\":" << report.passed << ",\"total\":" << report.total
            << ",\"checks\":[";
        for (std::size_t i = 0; i < report.checks.size(); ++i)
        {
            if (i) out << ',';
            const auto& check = report.checks[i];
            out << "{\"name\":\"" << JsonEscape(check.name)
                << "\",\"ok\":" << (check.ok ? "true" : "false")
                << ",\"detail\":\"" << JsonEscape(check.detail) << "\"}";
        }
        out << "],\"observability\":{\"retained_samples\":"
            << report.observability.retained_samples
            << ",\"capacity\":" << report.observability.capacity
            << ",\"metrics\":[";
        for (std::size_t i = 0; i < report.observability.metrics.size(); ++i)
        {
            if (i) out << ',';
            const auto& metric = report.observability.metrics[i];
            out << "{\"id\":\"" << JsonEscape(metric.id)
                << "\",\"category\":\"" << JsonEscape(metric.category)
                << "\",\"kind\":\"" << JsonEscape(metric.kind)
                << "\",\"unit\":\"" << JsonEscape(metric.unit)
                << "\",\"quality\":\"" << JsonEscape(metric.quality)
                << "\",\"samples\":" << metric.samples
                << ",\"last_value\":" << metric.last_value;
            if (metric.kind == "counter")
                out << ",\"retained_total\":" << metric.retained_total;
            out << '}';
        }
        out << "]}}";
        return out.str();
    }

    if (operation == "os2-lab-status")
    {
        std::string extra;
        if (input >> extra)
            return Error("unexpected_request_fields");
        const bool has_nix = std::filesystem::exists("/nix/var/nix/profiles/default/bin/nix") ||
            std::filesystem::exists("/run/current-system/sw/bin/nix");
        const bool has_qemu = std::filesystem::exists("/usr/bin/qemu-system-x86_64");
        const bool has_xorriso = std::filesystem::exists("/usr/bin/xorriso");
        return "{\"ok\":true,\"wp13_status\":\"done\",\"nix_installed\":" +
            std::string(has_nix ? "true" : "false") +
            ",\"qemu_installed\":" + (has_qemu ? "true" : "false") +
            ",\"xorriso_installed\":" + (has_xorriso ? "true" : "false") +
            ",\"flake_targets\":[\"iso\",\"sovereign-vm\",\"sovereign-node-vm\",\"sovereign-vm-minimal\"]}";
    }

    if (operation == "workspace-catalog")
    {
        std::string extra;
        if (input >> extra)
            return Error("unexpected_request_fields");
        const auto& blueprints = sovereign::workspace::StagedBlueprints();
        std::ostringstream out;
        out << "{\"ok\":true,\"count\":" << blueprints.size() << ",\"blueprints\":[";
        for (std::size_t i = 0; i < blueprints.size(); ++i)
        {
            if (i) out << ',';
            const auto& blueprint = blueprints[i];
            out << "{\"slug\":\"" << JsonEscape(blueprint.slug)
                << "\",\"title\":\"" << JsonEscape(blueprint.title)
                << "\",\"authority_boundary\":\"" << JsonEscape(blueprint.authority_boundary)
                << "\",\"maturity\":\"" << JsonEscape(blueprint.maturity)
                << "\",\"store\":\"repoman+flatpak\",\"terminal\":\"tmux+konsole\""
                << ",\"integrations\":" << blueprint.integrations.size() << "}";
        }
        out << "]}";
        return out.str();
    }

    if (operation == "workspace-runtime-activation-request")
    {
        std::string session_hex, provider_id, key_id, catalog_digest, summary_hex, extra;
        if (!(input >> session_hex >> provider_id >> key_id >> catalog_digest >> summary_hex) ||
            (input >> extra))
            return Error("invalid_workspace_runtime_activation_request");
        const auto valid_token = [](const std::string& value) {
            return !value.empty() && value.size() <= 128 &&
                std::all_of(value.begin(), value.end(), [](unsigned char ch) {
                    return std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-';
                });
        };
        if (!valid_token(provider_id) || !valid_token(key_id) ||
            catalog_digest.size() != 71 || catalog_digest.rfind("sha256:", 0) != 0 ||
            !std::all_of(catalog_digest.begin() + 7, catalog_digest.end(),
                [](unsigned char ch) { return std::isxdigit(ch) && !std::isupper(ch); }) ||
            summary_hex.empty() || summary_hex.size() > 1024 ||
            (summary_hex.size() % 2) != 0 ||
            !std::all_of(summary_hex.begin(), summary_hex.end(),
                [](unsigned char ch) { return std::isxdigit(ch); }))
            return Error("invalid_workspace_runtime_activation_arguments");

        sovereign::identity::Session session{};
        if (!ActiveSession(host, session_hex, session))
            return Error("authenticated_session_required");
        const auto roles = host.Identity().GetRoles(session.principal_id);
        if (!roles.Ok())
            return Error("activation_request_role_lookup_failed");
        auto requester_role = sovereign::governance::GovernanceRole::Guest;
        for (const auto& role_name : roles.value)
        {
            const auto role = sovereign::governance::RoleFromString(role_name);
            if (sovereign::governance::AtLeast(role, sovereign::governance::GovernanceRole::Owner))
            {
                requester_role = sovereign::governance::GovernanceRole::Owner;
                break;
            }
            if (sovereign::governance::AtLeast(role, sovereign::governance::GovernanceRole::Administrator))
                requester_role = sovereign::governance::GovernanceRole::Administrator;
            else if (sovereign::governance::AtLeast(role, sovereign::governance::GovernanceRole::Operator) &&
                !sovereign::governance::AtLeast(requester_role, sovereign::governance::GovernanceRole::Operator))
                requester_role = sovereign::governance::GovernanceRole::Operator;
        }

        auto hex_digit = [](unsigned char ch) -> unsigned int {
            if (ch >= '0' && ch <= '9') return ch - '0';
            if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
            return ch - 'A' + 10;
        };
        std::string summary;
        summary.reserve(summary_hex.size() / 2);
        for (std::size_t i = 0; i < summary_hex.size(); i += 2)
            summary.push_back(static_cast<char>(
                (hex_digit(static_cast<unsigned char>(summary_hex[i])) << 4) |
                hex_digit(static_cast<unsigned char>(summary_hex[i + 1]))));
        if (summary.empty() || summary.size() > 512 ||
            summary.find('\0') != std::string::npos)
            return Error("invalid_activation_summary");

        const auto request = host.RequestWorkspaceRuntimeProviderActivation(
            session.principal_id, requester_role, provider_id, key_id, catalog_digest, summary);
        if (!request.Ok())
            return Error("workspace_runtime_activation_request_failed");
        return "{\"ok\":true,\"status\":\"pending_owner_approval\",\"decision_id\":\"" +
            sovereign::ToHex(request.value.bytes) +
            "\",\"owner_approval_required\":true,\"activation_performed\":false}";
    }

    if (operation == "workspace-runtime-prepare")
    {
        std::string session_hex, workspace_slug, payload_hex, extra;
        if (!(input >> session_hex >> workspace_slug >> payload_hex) || (input >> extra) ||
            !ValidCapabilityId(workspace_slug) || payload_hex.size() > 7000)
            return Error("invalid_workspace_runtime_prepare_request");
        sovereign::identity::Session session{};
        if (!ActiveSession(host, session_hex, session) || !OwnerSession(host, session))
            return Error("authenticated_owner_session_required");

        sovereign::workspace_runtime::ExecuteRequest execute;
        if (!DecodePayloadBlob(payload_hex, false, execute))
            return Error("invalid_workspace_runtime_execute_payload");
        const auto prepared = host.PrepareWorkspaceRuntimeExecute(
            session.principal_id, workspace_slug, execute.task_id,
            execute.working_directory_relative, execute.arguments,
            execute.timeout_ms, NowUnixSeconds());
        if (!prepared.Ok())
            return Error(std::string("workspace_runtime_prepare_failed:") +
                sovereign::workspace_runtime::ToString(prepared.error));

        const auto* payload = std::get_if<sovereign::workspace_runtime::ExecuteRequest>(&prepared.payload);
        if (payload == nullptr)
            return Error("workspace_runtime_prepare_payload_mismatch");
        const auto& context = prepared.context;
        std::ostringstream out;
        out << "{\"ok\":true,\"status\":\"pending_owner_approval\","
            << "\"decision_id\":\"" << sovereign::ToHex(prepared.decision_id.bytes) << "\","
            << "\"action\":\"workspace.runtime.execute\","
            << "\"authorization_evidence_ref\":\"" << JsonEscape(prepared.authorization_evidence_ref) << "\","
            << "\"owner_approval_required\":true,\"dispatch_performed\":false,"
            << "\"context\":{"
            << "\"request_id\":\"" << JsonEscape(context.request_id) << "\","
            << "\"idempotency_key\":\"" << JsonEscape(context.idempotency_key) << "\","
            << "\"core_nonce\":\"" << JsonEscape(context.core_nonce) << "\","
            << "\"core_host_id\":\"" << JsonEscape(context.core_host_id) << "\","
            << "\"workspace_id_hex\":\"" << JsonEscape(context.workspace_id_hex) << "\","
            << "\"workspace_slug\":\"" << JsonEscape(context.workspace_slug) << "\","
            << "\"substrate\":\"" << JsonEscape(context.substrate) << "\","
            << "\"runtime_instance_id\":\"" << JsonEscape(context.runtime_instance_id) << "\","
            << "\"instance_generation\":" << context.instance_generation << ','
            << "\"image_digest\":\"" << JsonEscape(context.image_digest) << "\","
            << "\"profile_digest\":\"" << JsonEscape(context.profile_digest) << "\","
            << "\"policy_digest\":\"" << JsonEscape(context.policy_digest) << "\","
            << "\"resource_policy_digest\":\"" << JsonEscape(context.resource_policy_digest) << "\","
            << "\"isolation_policy_digest\":\"" << JsonEscape(context.isolation_policy_digest) << "\","
            << "\"issued_at_unix\":" << context.issued_at_unix << ','
            << "\"expires_at_unix\":" << context.expires_at_unix << ','
            << "\"request_payload_digest\":\"" << JsonEscape(context.request_payload_digest) << "\"},"
            << "\"payload\":{"
            << "\"task_id\":\"" << JsonEscape(payload->task_id) << "\","
            << "\"task_digest\":\"" << JsonEscape(payload->task_digest) << "\","
            << "\"capability_id\":\"" << JsonEscape(payload->capability_id) << "\","
            << "\"working_directory_relative\":\"" << JsonEscape(payload->working_directory_relative) << "\","
            << "\"timeout_ms\":" << payload->timeout_ms << ",\"arguments\":[";
        for (std::size_t i = 0; i < payload->arguments.size(); ++i)
        {
            if (i) out << ',';
            out << "\"" << JsonEscape(payload->arguments[i]) << "\"";
        }
        out << "]}}";
        return out.str();
    }

    if (operation == "workspace-runtime-dispatch")
    {
        std::string session_hex, decision_hex, context_hex, payload_hex, extra;
        if (!(input >> session_hex >> decision_hex >> context_hex >> payload_hex) ||
            (input >> extra) || decision_hex.size() != 32 ||
            context_hex.size() > 5000 || payload_hex.size() > 3000)
            return Error("invalid_workspace_runtime_dispatch_request");
        sovereign::identity::Session session{};
        if (!ActiveSession(host, session_hex, session) || !OwnerSession(host, session))
            return Error("authenticated_owner_session_required");

        sovereign::governance::DecisionId decision_id{};
        if (!sovereign::FromHex(decision_hex, decision_id.bytes))
            return Error("invalid_workspace_runtime_decision_id");
        sovereign::workspace_runtime::ProviderRequestContext context;
        if (!DecodeRuntimeContextBlob(context_hex, context))
            return Error("invalid_workspace_runtime_context");
        sovereign::workspace_runtime::ExecuteRequest execute;
        if (!DecodePayloadBlob(payload_hex, true, execute))
            return Error("invalid_workspace_runtime_execute_payload");

        const auto dispatched = host.DispatchWorkspaceRuntime(
            session.principal_id, decision_id, context, execute, NowUnixSeconds());
        if (!dispatched.Ok())
            return Error(std::string("workspace_runtime_dispatch_failed:") +
                sovereign::workspace_runtime::ToString(dispatched.error));
        const auto& receipt = dispatched.receipt;
        std::ostringstream out;
        out << "{\"ok\":true,\"operation\":\"execute\","
            << "\"outcome\":\"" << sovereign::workspace_runtime::ToString(receipt.outcome) << "\","
            << "\"runtime_instance_id\":\"" << JsonEscape(receipt.runtime_instance_id) << "\","
            << "\"instance_generation\":" << receipt.instance_generation << ','
            << "\"provider_sequence\":" << receipt.provider_sequence << ','
            << "\"exit_status\":";
        if (receipt.exit_status.has_value()) out << *receipt.exit_status;
        else out << "null";
        out << ",\"result_digest\":\"" << JsonEscape(receipt.result_digest)
            << "\",\"output\":\"" << JsonEscape(dispatched.result_output) << "\"}";
        return out.str();
    }

    if (operation == "governance-pending")
    {
        std::string session_hex, extra;
        if (!(input >> session_hex) || (input >> extra))
            return Error("invalid_governance_pending_request");
        sovereign::identity::Session session{};
        if (!ActiveSession(host, session_hex, session) || !OwnerSession(host, session))
            return Error("authenticated_owner_session_required");
        const auto pending = host.Governance().ListPending();
        if (!pending.Ok())
            return Error("governance_pending_list_failed");
        std::ostringstream out;
        out << "{\"ok\":true,\"pending\":[";
        bool first = true;
        for (const auto& decision : pending.value)
        {
            if (!first)
                out << ',';
            first = false;
            const auto id = sovereign::ToHex(decision.id.bytes);
            out << "{\"id\":\"" << id
                << "\",\"action\":\"" << JsonEscape(decision.action)
                << "\",\"summary\":\"" << JsonEscape(decision.summary)
                << "\",\"raw\":\"" << id << ' '
                << JsonEscape(decision.action) << ' '
                << JsonEscape(decision.summary) << "\"}";
        }
        out << "],\"count\":" << pending.value.size() << "}";
        return out.str();
    }

    if (operation == "governance-decide")
    {
        std::string session_hex, verb, decision_hex, reason_hex, extra;
        if (!(input >> session_hex >> verb >> decision_hex >> reason_hex) ||
            (input >> extra))
            return Error("invalid_governance_decision_request");
        if ((verb != "approve" && verb != "reject") ||
            decision_hex.size() != 32 ||
            !std::all_of(decision_hex.begin(), decision_hex.end(),
                [](unsigned char ch) { return std::isxdigit(ch); }) ||
            reason_hex.empty() || reason_hex.size() > 1024 ||
            (reason_hex.size() % 2) != 0 ||
            !std::all_of(reason_hex.begin(), reason_hex.end(),
                [](unsigned char ch) { return std::isxdigit(ch); }))
            return Error("invalid_governance_decision_arguments");

        sovereign::identity::Session session{};
        if (!ActiveSession(host, session_hex, session) || !OwnerSession(host, session))
            return Error("authenticated_owner_session_required");

        std::string reason;
        reason.reserve(reason_hex.size() / 2);
        auto hex_digit = [](unsigned char ch) -> unsigned int {
            if (ch >= '0' && ch <= '9') return ch - '0';
            if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
            return ch - 'A' + 10;
        };
        for (std::size_t i = 0; i < reason_hex.size(); i += 2)
            reason.push_back(static_cast<char>(
                (hex_digit(static_cast<unsigned char>(reason_hex[i])) << 4) |
                hex_digit(static_cast<unsigned char>(reason_hex[i + 1]))));
        if (reason.empty() || reason.size() > 512 ||
            reason.find('\0') != std::string::npos)
            return Error("invalid_governance_reason");

        sovereign::governance::DecisionId decision_id{};
        if (!sovereign::FromHex(decision_hex, decision_id.bytes))
            return Error("invalid_decision_id");
        sovereign::audit::AuditEntry audit;
        audit.category = "governance";
        audit.action = verb + "_requested";
        audit.actor = session.principal_id;
        audit.subject = decision_hex;
        audit.detail = reason;
        if (!host.Audit().Append(audit).Ok())
            return Error("governance_audit_unavailable");

        const auto changed = verb == "approve"
            ? host.Governance().Approve(session.principal_id,
                sovereign::governance::GovernanceRole::Owner, decision_id, reason)
            : host.Governance().Reject(session.principal_id,
                sovereign::governance::GovernanceRole::Owner, decision_id, reason);
        if (!changed.Ok())
            return Error("governance_decision_failed");

        audit.action = verb;
        if (!host.Audit().Append(audit).Ok())
            return Error("governance_decision_audit_append_failed");

        return "{\"ok\":true,\"decision_id\":\"" + decision_hex +
            "\",\"status\":\"" + (verb == "approve" ? "approved" : "rejected") + "\"}";
    }

    if (operation == "capability-set")
    {
        std::string session_hex, verb, capability_id, decision_hex, extra;
        if (!(input >> session_hex >> verb >> capability_id) ||
            (input >> decision_hex && (input >> extra)))
            return Error("invalid_capability_set_request");
        if ((verb != "enable" && verb != "disable") ||
            !ValidCapabilityId(capability_id) ||
            (!decision_hex.empty() &&
                (decision_hex.size() != 32 ||
                 !std::all_of(decision_hex.begin(), decision_hex.end(),
                     [](unsigned char ch) { return std::isxdigit(ch); }))))
            return Error("invalid_capability_set_arguments");

        sovereign::identity::Session session{};
        if (!ActiveSession(host, session_hex, session))
            return Error("active_session_required");

        if (verb == "enable")
        {
            if (decision_hex.empty())
            {
                const auto recommendation = host.Cognitive().RecommendAction(
                    session.principal_id, "capability.enable", capability_id,
                    "mission-control");
                if (!recommendation.Ok())
                    return Error("capability_enable_approval_request_failed");
                return "{\"ok\":true,\"id\":\"" + JsonEscape(capability_id) +
                    "\",\"enabled\":false,\"pending_approval\":true,\"decision_id\":\"" +
                    sovereign::ToHex(recommendation.value.governance_decision_id) + "\"}";
            }

            if (!OwnerSession(host, session))
                return Error("active_owner_session_required");
            sovereign::governance::DecisionId decision_id{};
            if (!sovereign::FromHex(decision_hex, decision_id.bytes))
                return Error("invalid_decision_id");
            const auto decision = host.Governance().Get(decision_id);
            if (!decision.Ok() ||
                decision.value.status != sovereign::governance::DecisionStatus::Approved ||
                decision.value.action != "capability.enable" ||
                decision.value.summary != capability_id ||
                decision.value.resolved_by != session.principal_id ||
                decision.value.resolution_reason.empty())
                return Error("owner_approval_scope_or_status_invalid");
        }

        auto& registry = host.Capabilities();
        const auto changed = registry.SetEnabled(capability_id, verb == "enable");
        if (!changed.Ok())
            return Error("capability_update_failed");

        sovereign::audit::AuditEntry audit;
        audit.category = "capability";
        audit.action = verb == "enable" ? "enabled" : "disabled";
        audit.actor = session.principal_id;
        audit.subject = capability_id;
        audit.detail = "mission_control_daemon_ipc";
        if (!host.Audit().Append(audit).Ok())
            return Error("capability_audit_append_failed");

        return "{\"ok\":true,\"id\":\"" + JsonEscape(capability_id) +
            "\",\"enabled\":" + std::string(verb == "enable" ? "true" : "false") +
            ",\"pending_approval\":false}";
    }

    return Error("unsupported_mission_control_operation");
}
} // namespace sovereign::daemon
