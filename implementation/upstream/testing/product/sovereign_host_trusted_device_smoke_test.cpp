#include "sovereign_host.hpp"
#include "mission_control_control.hpp"
#include "test_require.hpp"

#include <array>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <openssl/evp.h>
#include <unistd.h>

using namespace sovereign::product;

namespace
{
struct DeviceKeyPair
{
    std::array<std::uint8_t, 32> private_key{};
    std::array<std::uint8_t, 32> public_key{};
};

DeviceKeyPair MakeKeyPair()
{
    DeviceKeyPair pair;
    EVP_PKEY_CTX* context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    REQUIRE(context != nullptr);
    REQUIRE(EVP_PKEY_keygen_init(context) == 1);
    EVP_PKEY* key = nullptr;
    REQUIRE(EVP_PKEY_keygen(context, &key) == 1);
    EVP_PKEY_CTX_free(context);
    std::size_t private_size = pair.private_key.size();
    std::size_t public_size = pair.public_key.size();
    REQUIRE(EVP_PKEY_get_raw_private_key(
        key, pair.private_key.data(), &private_size) == 1);
    REQUIRE(EVP_PKEY_get_raw_public_key(
        key, pair.public_key.data(), &public_size) == 1);
    EVP_PKEY_free(key);
    REQUIRE(private_size == pair.private_key.size());
    REQUIRE(public_size == pair.public_key.size());
    return pair;
}

std::vector<std::uint8_t> Sign(
    const std::array<std::uint8_t, 32>& private_key,
    const std::string& payload)
{
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, private_key.data(), private_key.size());
    REQUIRE(key != nullptr);
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    REQUIRE(context != nullptr);
    REQUIRE(EVP_DigestSignInit(context, nullptr, nullptr, nullptr, key) == 1);
    std::vector<std::uint8_t> signature(64);
    std::size_t size = signature.size();
    REQUIRE(EVP_DigestSign(context, signature.data(), &size,
        reinterpret_cast<const unsigned char*>(payload.data()), payload.size()) == 1);
    EVP_MD_CTX_free(context);
    EVP_PKEY_free(key);
    REQUIRE(size == 64);
    return signature;
}

template <typename Range>
std::string HexEncode(const Range& bytes)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const auto byte : bytes)
    {
        const auto value = static_cast<std::uint8_t>(byte);
        result.push_back(digits[value >> 4U]);
        result.push_back(digits[value & 0x0fU]);
    }
    return result;
}

std::vector<std::uint8_t> HexDecode(const std::string& value)
{
    REQUIRE((value.size() % 2) == 0);
    auto digit = [](char ch) -> unsigned int {
        if (ch >= '0' && ch <= '9') return static_cast<unsigned int>(ch - '0');
        if (ch >= 'a' && ch <= 'f') return static_cast<unsigned int>(ch - 'a' + 10);
        if (ch >= 'A' && ch <= 'F') return static_cast<unsigned int>(ch - 'A' + 10);
        REQUIRE(false);
        return 0;
    };
    std::vector<std::uint8_t> bytes;
    bytes.reserve(value.size() / 2);
    for (std::size_t i = 0; i < value.size(); i += 2)
        bytes.push_back(static_cast<std::uint8_t>(
            (digit(value[i]) << 4U) | digit(value[i + 1])));
    return bytes;
}

std::string JsonString(const std::string& json, const std::string& field)
{
    const auto marker = std::string(1, static_cast<char>(34)) + field +
        std::string{static_cast<char>(34), static_cast<char>(58), static_cast<char>(34)};
    const auto start = json.find(marker);
    REQUIRE(start != std::string::npos);
    const auto value_start = start + marker.size();
    const auto end = json.find('"', value_start);
    REQUIRE(end != std::string::npos);
    return json.substr(value_start, end - value_start);
}
} // namespace

int main()
{
    const auto root = std::filesystem::temp_directory_path() /
        "sovereign-host-trusted-device-smoke";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    HostConfig config;
    config.data_root = root;
    config.owner_trusted_device_verification_enabled = true;
    SovereignHost host(config);
    REQUIRE(host.Open());
    REQUIRE(host.OwnerTrustedDeviceVerificationReady());
    REQUIRE(!host.OwnerFaceVerificationReady());

    const auto owner_id = host.Identity().BootstrapOwner("owner", "owner-secret");
    REQUIRE(owner_id.Ok());
    const auto owner_session = host.Identity().Authenticate("owner", "owner-secret");
    REQUIRE(owner_session.Ok());

    const auto device = MakeKeyPair();
    constexpr const char* credential_id = "owner-device-primary";
    const auto enrollment_challenge =
        host.Identity().BeginOwnerTrustedDeviceEnrollmentChallenge(
            owner_session.value.id, credential_id, device.public_key);
    REQUIRE(enrollment_challenge.Ok());
    const auto enrollment_signature = Sign(
        device.private_key, enrollment_challenge.value.signing_payload);
    sovereign::identity::OwnerVerificationRequest enrollment_request{
        .credential_id = credential_id,
        .challenge_id = enrollment_challenge.value.challenge_id,
        .proof = enrollment_signature};
    REQUIRE(host.Identity().EnrollOwnerTrustedDevice(
        owner_session.value.id, enrollment_request).Ok());

    const auto verification_challenge =
        host.Identity().BeginOwnerTrustedDeviceVerificationChallenge(credential_id);
    REQUIRE(verification_challenge.Ok());
    const auto verification_signature = Sign(
        device.private_key, verification_challenge.value.signing_payload);
    sovereign::identity::OwnerVerificationRequest verification_request{
        .credential_id = credential_id,
        .challenge_id = verification_challenge.value.challenge_id,
        .proof = verification_signature};
    const auto device_session = host.Identity().AuthenticateOwnerWithMethod(
        sovereign::identity::OwnerVerificationMethod::TrustedDevice,
        verification_request);
    REQUIRE(device_session.Ok());
    REQUIRE(device_session.value.principal_id == owner_id.value);
    REQUIRE(device_session.value.auth_method ==
        sovereign::identity::CredentialType::TrustedDeviceVerification);
    REQUIRE(host.Identity().ValidateSession(device_session.value.id).Ok());

    const auto record_path = root / "identity" / "trusted-devices";
    REQUIRE(std::filesystem::exists(record_path));
    host.Close();

    // The production composition root must reopen the durable provider and
    // validate the same device credential after a Core process restart.
    SovereignHost reopened(config);
    REQUIRE(reopened.Open());
    REQUIRE(reopened.OwnerTrustedDeviceVerificationReady());
    REQUIRE(!reopened.OwnerFaceVerificationReady());
    REQUIRE(reopened.Identity().ValidateSession(device_session.value.id).Ok());

    const auto reopened_owner = reopened.Identity().Authenticate("owner", "owner-secret");
    REQUIRE(reopened_owner.Ok());
    const auto challenge_after_restart =
        reopened.Identity().BeginOwnerTrustedDeviceVerificationChallenge(credential_id);
    REQUIRE(challenge_after_restart.Ok());
    const auto signature_after_restart =
        Sign(device.private_key, challenge_after_restart.value.signing_payload);
    sovereign::identity::OwnerVerificationRequest request_after_restart{
        .credential_id = credential_id,
        .challenge_id = challenge_after_restart.value.challenge_id,
        .proof = signature_after_restart};
    REQUIRE(reopened.Identity().AuthenticateOwnerWithMethod(
        sovereign::identity::OwnerVerificationMethod::TrustedDevice,
        request_after_restart).Ok());

    REQUIRE(reopened.Identity().RevokeOwnerTrustedDeviceCredential(
        reopened_owner.value.id, credential_id).Ok());
    REQUIRE(reopened.Identity().ValidateSession(device_session.value.id).error ==
        sovereign::identity::IdentityError::SessionRevoked);
    REQUIRE(reopened.Identity().BeginOwnerTrustedDeviceVerificationChallenge(
        credential_id).error == sovereign::identity::IdentityError::NotFound);

    // The separately authorized desktop identity can use only the exact
    // trusted-device pairing/verification/revocation protocol.
    const uid_t trusted_desktop_uid = static_cast<uid_t>(::geteuid() + 1000);
    const auto trusted_desktop_gid = static_cast<gid_t>(::getegid() + 1000);
    const auto owner_session_hex = sovereign::ToHex(reopened_owner.value.id.bytes);
    const auto trusted_public_key = MakeKeyPair();
    constexpr const char* ipc_credential_id = "owner-device-ipc";
    const auto ipc_request = [&](const std::string& request) {
        return sovereign::daemon::HandleMissionControlControlRequest(
            request, trusted_desktop_uid, trusted_desktop_gid, reopened, nullptr,
            static_cast<uid_t>(-1), trusted_desktop_uid);
    };

    REQUIRE(ipc_request("daemon-status").find("peer_credentials_rejected") != std::string::npos);
    REQUIRE(ipc_request("camera-capability-check").find("peer_credentials_rejected") != std::string::npos);
    REQUIRE(ipc_request("owner-trusted-device-admin-reset").find("peer_credentials_rejected") !=
        std::string::npos);
    const auto untrusted_peer = sovereign::daemon::HandleMissionControlControlRequest(
        "owner-trusted-device-verification-challenge owner-device-primary",
        static_cast<uid_t>(trusted_desktop_uid + 1), trusted_desktop_gid,
        reopened, nullptr, static_cast<uid_t>(-1), trusted_desktop_uid);
    REQUIRE(untrusted_peer.find("peer_credentials_rejected") != std::string::npos);

    const auto ipc_enrollment = ipc_request(
        "owner-trusted-device-enrollment-challenge " + owner_session_hex + " " +
        ipc_credential_id + " " + HexEncode(trusted_public_key.public_key));
    REQUIRE(ipc_enrollment.find(R"("ok":true)") != std::string::npos);
    const auto ipc_enrollment_challenge_id = JsonString(ipc_enrollment, "challenge_id");
    const auto ipc_enrollment_payload = HexDecode(JsonString(ipc_enrollment, "signing_payload_hex"));
    const std::string ipc_enrollment_payload_text(
        ipc_enrollment_payload.begin(), ipc_enrollment_payload.end());
    const auto ipc_enrollment_signature = Sign(
        trusted_public_key.private_key, ipc_enrollment_payload_text);
    const auto ipc_enrollment_result = ipc_request(
        "owner-trusted-device-enrollment-proof " + owner_session_hex + " " +
        ipc_credential_id + " " + ipc_enrollment_challenge_id + " " +
        HexEncode(ipc_enrollment_signature));
    REQUIRE(ipc_enrollment_result.find(R"("enrolled":true)") != std::string::npos);

    const auto ipc_verification_challenge = ipc_request(
        "owner-trusted-device-verification-challenge " + std::string(ipc_credential_id));
    REQUIRE(ipc_verification_challenge.find(R"("ok":true)") != std::string::npos);
    const auto ipc_verification_challenge_id =
        JsonString(ipc_verification_challenge, "challenge_id");
    const auto ipc_verification_payload = HexDecode(
        JsonString(ipc_verification_challenge, "signing_payload_hex"));
    const std::string ipc_verification_payload_text(
        ipc_verification_payload.begin(), ipc_verification_payload.end());
    const auto ipc_verification_signature = Sign(
        trusted_public_key.private_key, ipc_verification_payload_text);
    const auto ipc_verification_result = ipc_request(
        "owner-trusted-device-verification-proof " + std::string(ipc_credential_id) + " " +
        ipc_verification_challenge_id + " " + HexEncode(ipc_verification_signature));
    REQUIRE(ipc_verification_result.find(R"("ok":true)") != std::string::npos);
    const auto issued_session = JsonString(ipc_verification_result, "session_id");
    REQUIRE(issued_session.size() == 32);

    const auto ipc_revocation = ipc_request(
        "owner-trusted-device-revoke " + owner_session_hex + " " +
        std::string(ipc_credential_id));
    REQUIRE(ipc_revocation.find(R"("revoked":true)") != std::string::npos);
    REQUIRE(ipc_request(
        "owner-trusted-device-verification-challenge " + std::string(ipc_credential_id))
        .find("owner_trusted_device_verification_challenge_failed") != std::string::npos);

    // A trusted-device desktop UID cannot invoke the face or general control API,
    // and the separate socket remains unavailable to all other UIDs.
    REQUIRE(ipc_request("owner-face-verification-challenge owner-face-primary")
        .find("peer_credentials_rejected") != std::string::npos);
    reopened.Close();

    std::filesystem::remove_all(root, ec);
    std::cout << "sovereign_host_trusted_device_smoke_test: OK\n";
    return 0;
}
