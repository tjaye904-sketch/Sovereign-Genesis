#include "provider_session_authority.hpp"
#include "../common/secure_random.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>

#include <openssl/evp.h>

namespace sovereign::workspace_runtime
{
namespace
{

bool ValidText(const std::string& value, std::size_t maximum)
{
    return !value.empty() && value.size() <= maximum && value.find('\0') == std::string::npos;
}

void AppendU32(std::string& out, std::uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<char>((value >> shift) & 0xffU));
}

void AppendU64(std::string& out, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8)
        out.push_back(static_cast<char>((value >> shift) & 0xffU));
}

void AppendString(std::string& out, const std::string& value)
{
    AppendU32(out, static_cast<std::uint32_t>(value.size()));
    out.append(value);
}

std::string Sha256Hex(const std::string& value)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &size, EVP_sha256(), nullptr) != 1 || size != 32)
        return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string result = "sha256:";
    result.reserve(71);
    for (unsigned int i = 0; i < size; ++i)
    {
        result.push_back(kHex[digest[i] >> 4]);
        result.push_back(kHex[digest[i] & 0x0fU]);
    }
    return result;
}

bool ValidDescriptor(const ProviderDescriptor& descriptor)
{
    if (!ValidText(descriptor.provider_id, 128) || !ValidText(descriptor.provider_version, 64) ||
        descriptor.protocol_version != 1 || descriptor.supported_substrates.empty() ||
        descriptor.supported_substrates.size() > 16 || descriptor.supported_operations.empty() ||
        descriptor.supported_operations.size() > 16)
        return false;
    for (std::size_t i = 0; i < descriptor.supported_substrates.size(); ++i)
    {
        if (!ValidText(descriptor.supported_substrates[i], 32) ||
            std::find(descriptor.supported_substrates.begin(),
                descriptor.supported_substrates.begin() + static_cast<std::ptrdiff_t>(i),
                descriptor.supported_substrates[i]) !=
                descriptor.supported_substrates.begin() + static_cast<std::ptrdiff_t>(i))
            return false;
    }
    for (std::size_t i = 0; i < descriptor.supported_operations.size(); ++i)
    {
        if (descriptor.supported_operations[i] == RuntimeOperation::Invalid ||
            static_cast<std::uint32_t>(descriptor.supported_operations[i]) >
                static_cast<std::uint32_t>(RuntimeOperation::Destroy) ||
            std::find(descriptor.supported_operations.begin(),
                descriptor.supported_operations.begin() + static_cast<std::ptrdiff_t>(i),
                descriptor.supported_operations[i]) !=
                descriptor.supported_operations.begin() + static_cast<std::ptrdiff_t>(i))
            return false;
    }
    return true;
}

bool SameDescriptor(const ProviderDescriptor& a, const ProviderDescriptor& b)
{
    return a.provider_id == b.provider_id && a.provider_version == b.provider_version &&
        a.protocol_version == b.protocol_version && a.supported_substrates == b.supported_substrates &&
        a.supported_operations == b.supported_operations && a.test_only == b.test_only;
}

std::string RandomHex(std::size_t byte_count)
{
    if (byte_count == 0 || byte_count > 64)
        return {};
    std::array<unsigned char, 64> bytes{};
    if (!common::FillSecureRandomBytes(std::span<std::uint8_t>(bytes.data(), byte_count)))
        return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string result;
    result.reserve(byte_count * 2);
    for (std::size_t i = 0; i < byte_count; ++i)
    {
        result.push_back(kHex[bytes[i] >> 4]);
        result.push_back(kHex[bytes[i] & 0x0fU]);
    }
    return result;
}

bool VerifyEd25519(
    const ProviderPublicKey& key,
    const std::string& message,
    const std::array<std::uint8_t, 64>& signature)
{
    EVP_PKEY* public_key = EVP_PKEY_new_raw_public_key(
        EVP_PKEY_ED25519, nullptr, key.ed25519_public_key.data(), key.ed25519_public_key.size());
    if (public_key == nullptr)
        return false;
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (context == nullptr)
    {
        EVP_PKEY_free(public_key);
        return false;
    }
    const bool valid = EVP_DigestVerifyInit(context, nullptr, nullptr, nullptr, public_key) == 1 &&
        EVP_DigestVerify(context, signature.data(), signature.size(),
            reinterpret_cast<const unsigned char*>(message.data()), message.size()) == 1;
    EVP_MD_CTX_free(context);
    EVP_PKEY_free(public_key);
    return valid;
}

} // namespace

std::string ProviderDescriptorDigest(const ProviderDescriptor& descriptor)
{
    if (!ValidDescriptor(descriptor))
        return {};
    std::string message;
    AppendString(message, "sovereign-provider-descriptor-v1");
    AppendString(message, descriptor.provider_id);
    AppendString(message, descriptor.provider_version);
    AppendU32(message, descriptor.protocol_version);
    AppendU32(message, static_cast<std::uint32_t>(descriptor.supported_substrates.size()));
    for (const auto& substrate : descriptor.supported_substrates)
        AppendString(message, substrate);
    AppendU32(message, static_cast<std::uint32_t>(descriptor.supported_operations.size()));
    for (const auto operation : descriptor.supported_operations)
        AppendU32(message, static_cast<std::uint32_t>(operation));
    message.push_back(static_cast<char>(descriptor.test_only ? 1 : 0));
    return Sha256Hex(message);
}

std::string CanonicalProviderHandshakeMessage(
    const ProviderHandshakeChallenge& challenge,
    const ProviderHandshakeResponse& response)
{
    if (!ValidText(challenge.challenge_id, 64) || !ValidText(challenge.session_id, 64) ||
        !ValidText(challenge.session_nonce, 128) || !ValidText(challenge.core_host_id, 128) ||
        !ValidText(challenge.provider_id, 128) || !ValidText(challenge.provider_version, 64) ||
        !ValidText(challenge.descriptor_digest, 71) || !ValidText(response.signing_key_id, 128))
        return {};
    const auto response_descriptor_digest = ProviderDescriptorDigest(response.descriptor);
    if (response_descriptor_digest.empty())
        return {};
    std::string message;
    AppendString(message, "sovereign-provider-handshake-v1");
    AppendString(message, challenge.challenge_id);
    AppendString(message, challenge.session_id);
    AppendString(message, challenge.session_nonce);
    AppendString(message, challenge.core_host_id);
    AppendString(message, challenge.provider_id);
    AppendString(message, challenge.provider_version);
    AppendU32(message, challenge.protocol_version);
    AppendString(message, challenge.descriptor_digest);
    AppendU64(message, challenge.issued_at_unix);
    AppendU64(message, challenge.expires_at_unix);
    AppendString(message, response.challenge_id);
    AppendString(message, response.session_id);
    AppendString(message, response.session_nonce);
    AppendString(message, response.core_host_id);
    AppendString(message, response.signing_key_id);
    AppendU64(message, response.responded_at_unix);
    AppendString(message, response_descriptor_digest);
    return message;
}

RuntimeProviderError ProviderSessionAuthority::AppendAudit(
    const char* action,
    const std::string& provider_id,
    const std::string& key_id,
    const std::string& detail)
{
    audit::AuditEntry entry;
    entry.category = "workspace_runtime_session";
    entry.action = action;
    entry.subject = provider_id + "/" + key_id;
    entry.detail = detail;
    return audit_log_.Append(entry).Ok() ?
        RuntimeProviderError::Ok : RuntimeProviderError::AuditUnavailable;
}

ProviderSessionResult ProviderSessionAuthority::Establish(
    WorkspaceRuntimeProvider& provider,
    const ProviderDescriptor& trusted_descriptor,
    const std::string& core_host_id,
    ProviderTrustRegistry& trust_registry,
    std::uint64_t now_unix,
    std::uint64_t session_ttl_seconds,
    ReceiptVerificationPolicy verification_policy)
{
    ProviderSessionResult result;
    const auto audit_chain = audit_log_.VerifyChain();
    if (!audit_chain.Ok() || !audit_chain.value)
    {
        result.error = RuntimeProviderError::AuditUnavailable;
        return result;
    }
    const auto finish = [&](RuntimeProviderError error, const std::string& key_id = std::string{}) {
        result.error = error;
        const auto logged = AppendAudit(error == RuntimeProviderError::Ok ?
            "provider_session_established" : "provider_session_denied",
            trusted_descriptor.provider_id, key_id, std::string("result=") + ToString(error));
        if (logged != RuntimeProviderError::Ok)
            result.error = logged;
        return result;
    };

    if (!ValidDescriptor(trusted_descriptor) || !ValidText(core_host_id, 128) ||
        now_unix == 0 || session_ttl_seconds < 30 || session_ttl_seconds > 3600 ||
        now_unix > std::numeric_limits<std::uint64_t>::max() - session_ttl_seconds)
        return finish(RuntimeProviderError::InvalidRequest);
    if (trusted_descriptor.test_only && !verification_policy.allow_test_provider)
        return finish(RuntimeProviderError::TestProviderNotAllowed);
    if (!trust_registry.Durable() && !verification_policy.allow_ephemeral_trust_store)
        return finish(RuntimeProviderError::TrustStoreNotDurable);
    ProviderDescriptor live_descriptor;
    try
    {
        live_descriptor = provider.InspectProvider();
    }
    catch (...)
    {
        return finish(RuntimeProviderError::Unavailable);
    }
    if (!ValidDescriptor(live_descriptor) || !SameDescriptor(live_descriptor, trusted_descriptor))
        return finish(RuntimeProviderError::ProviderDescriptorMismatch);

    ProviderHandshakeChallenge challenge;
    challenge.challenge_id = RandomHex(16);
    challenge.session_id = RandomHex(16);
    challenge.session_nonce = RandomHex(32);
    challenge.core_host_id = core_host_id;
    challenge.provider_id = trusted_descriptor.provider_id;
    challenge.provider_version = trusted_descriptor.provider_version;
    challenge.protocol_version = trusted_descriptor.protocol_version;
    challenge.descriptor_digest = ProviderDescriptorDigest(trusted_descriptor);
    challenge.issued_at_unix = now_unix;
    challenge.expires_at_unix = now_unix + session_ttl_seconds;
    if (challenge.challenge_id.empty() || challenge.session_id.empty() ||
        challenge.session_nonce.empty() || challenge.descriptor_digest.empty())
        return finish(RuntimeProviderError::Unavailable);

    if (AppendAudit("provider_handshake_requested", trusted_descriptor.provider_id, {},
        "session=" + challenge.session_id + ";descriptor=" + challenge.descriptor_digest) !=
        RuntimeProviderError::Ok)
        return finish(RuntimeProviderError::AuditUnavailable);

    ProviderHandshakeResponse response;
    try
    {
        response = provider.Handshake(challenge);
    }
    catch (...)
    {
        return finish(RuntimeProviderError::Unavailable);
    }
    if (!SameDescriptor(response.descriptor, trusted_descriptor) ||
        response.challenge_id != challenge.challenge_id ||
        response.session_id != challenge.session_id ||
        response.session_nonce != challenge.session_nonce ||
        response.core_host_id != challenge.core_host_id ||
        !ValidText(response.signing_key_id, 128))
        return finish(RuntimeProviderError::ContextMismatch, response.signing_key_id);

    const auto skew = verification_policy.max_clock_skew_seconds;
    const auto earliest = now_unix > skew ? now_unix - skew : 0;
    const auto latest = now_unix > std::numeric_limits<std::uint64_t>::max() - skew ?
        std::numeric_limits<std::uint64_t>::max() : now_unix + skew;
    if (response.responded_at_unix < earliest || response.responded_at_unix > latest ||
        response.responded_at_unix > challenge.expires_at_unix)
        return finish(RuntimeProviderError::TimestampInvalid, response.signing_key_id);

    ProviderPublicKey public_key;
    if (!trust_registry.Resolve(trusted_descriptor.provider_id, response.signing_key_id, public_key))
        return finish(RuntimeProviderError::UnknownProviderKey, response.signing_key_id);
    const auto message = CanonicalProviderHandshakeMessage(challenge, response);
    if (message.empty() || !VerifyEd25519(public_key, message, response.signature))
        return finish(RuntimeProviderError::SignatureInvalid, response.signing_key_id);

    result.session.provider_id = trusted_descriptor.provider_id;
    result.session.provider_version = trusted_descriptor.provider_version;
    result.session.core_host_id = core_host_id;
    result.session.session_id = challenge.session_id;
    result.session.session_nonce = challenge.session_nonce;
    result.session.signing_key_id = response.signing_key_id;
    result.session.issued_at_unix = now_unix;
    result.session.expires_at_unix = challenge.expires_at_unix;
    if (!trust_registry.RegisterSession(result.session))
        return finish(RuntimeProviderError::SessionRegistrationFailed, response.signing_key_id);
    auto completed = finish(RuntimeProviderError::Ok, response.signing_key_id);
    if (!completed.Ok())
        (void)trust_registry.RevokeSession(result.session.provider_id, result.session.session_id, now_unix);
    return completed;
}

std::string ProviderSessionNonceDigest(const ProviderSession& session)
{
    if (session.session_nonce.size() != 64 ||
        !std::all_of(session.session_nonce.begin(), session.session_nonce.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        }))
        return {};
    return Sha256Hex(session.session_nonce);
}

} // namespace sovereign::workspace_runtime
