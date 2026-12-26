#include "owner_trusted_device_verification_provider.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <limits>
#include <string_view>
#include <utility>

#include <openssl/evp.h>

namespace sovereign::identity
{
namespace
{

std::string HexEncode(std::span<const std::uint8_t> bytes)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const auto byte : bytes)
    {
        result.push_back(digits[byte >> 4U]);
        result.push_back(digits[byte & 0x0fU]);
    }
    return result;
}

std::string Sha256Hex(std::span<const std::uint8_t> bytes)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), digest.data(), &size,
            EVP_sha256(), nullptr) != 1 || size != 32)
        return {};
    return HexEncode(std::span<const std::uint8_t>(digest.data(), size));
}

bool VerifyEd25519(const std::array<std::uint8_t, 32>& public_key,
    std::string_view message, std::span<const std::uint8_t> signature)
{
    if (signature.size() != 64 || message.empty())
        return false;
    EVP_PKEY* key = EVP_PKEY_new_raw_public_key(
        EVP_PKEY_ED25519, nullptr, public_key.data(), public_key.size());
    if (key == nullptr)
        return false;
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (context == nullptr)
    {
        EVP_PKEY_free(key);
        return false;
    }
    const bool valid =
        EVP_DigestVerifyInit(context, nullptr, nullptr, nullptr, key) == 1 &&
        EVP_DigestVerify(context, signature.data(), signature.size(),
            reinterpret_cast<const unsigned char*>(message.data()), message.size()) == 1;
    EVP_MD_CTX_free(context);
    EVP_PKEY_free(key);
    return valid;
}

std::string PurposeName(OwnerTrustedDeviceChallengePurpose purpose)
{
    switch (purpose)
    {
        case OwnerTrustedDeviceChallengePurpose::Enrollment:
            return "enrollment";
        case OwnerTrustedDeviceChallengePurpose::Verification:
            return "verification";
        default:
            return {};
    }
}

bool ValidPublicKey(std::span<const std::uint8_t> key)
{
    return key.size() == 32 &&
        std::any_of(key.begin(), key.end(), [](std::uint8_t value) {
            return value != 0;
        });
}

} // namespace

LocalOwnerTrustedDeviceVerificationProvider::LocalOwnerTrustedDeviceVerificationProvider(
    OwnerTrustedDeviceStore& store,
    OwnerTrustedDeviceVerificationConfig config,
    common::SecureRandomBytesProvider random_bytes_provider,
    ClockProvider clock_provider,
    MonotonicClockProvider monotonic_clock_provider)
    : store_(store)
    , config_(config)
    , random_bytes_provider_(random_bytes_provider)
    , clock_provider_(std::move(clock_provider))
    , monotonic_clock_provider_(std::move(monotonic_clock_provider))
{
}

IdentityError LocalOwnerTrustedDeviceVerificationProvider::Open()
{
    std::lock_guard lock(mutex_);
    open_ = false;
    pending_challenges_.clear();
    if (config_.challenge_lifetime_seconds == 0 ||
        config_.challenge_lifetime_seconds > 300 ||
        config_.evidence_lifetime_seconds == 0 ||
        config_.evidence_lifetime_seconds > 600 ||
        config_.max_pending_challenges == 0 ||
        config_.max_pending_challenges > 256)
        return IdentityError::InvalidArgument;
    const auto status = store_.Open();
    if (status != IdentityError::Ok)
        return status;
    open_ = true;
    return IdentityError::Ok;
}

OwnerVerificationMethod
LocalOwnerTrustedDeviceVerificationProvider::Method() const noexcept
{
    return OwnerVerificationMethod::TrustedDevice;
}

bool LocalOwnerTrustedDeviceVerificationProvider::ValidCredentialId(
    const std::string& id)
{
    if (id.empty() || id.size() > 128 ||
        id.find("..") != std::string::npos)
        return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.';
    });
}

std::uint64_t LocalOwnerTrustedDeviceVerificationProvider::NowUnixSeconds() const
{
    if (clock_provider_)
        return clock_provider_();
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(now).count());
}

std::uint64_t LocalOwnerTrustedDeviceVerificationProvider::MonotonicMilliseconds() const
{
    if (monotonic_clock_provider_)
        return monotonic_clock_provider_();
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

Result<OwnerTrustedDeviceChallenge>
LocalOwnerTrustedDeviceVerificationProvider::CreateChallenge(
    OwnerTrustedDeviceChallengePurpose purpose,
    const std::string& credential_id,
    const PrincipalId& owner_principal_id,
    const std::array<std::uint8_t, 32>& public_key,
    std::uint64_t now_unix_seconds)
{
    Result<OwnerTrustedDeviceChallenge> result;
    const auto monotonic_now = MonotonicMilliseconds();
    for (auto it = pending_challenges_.begin(); it != pending_challenges_.end();)
    {
        if (it->second.expires_monotonic_milliseconds <= monotonic_now)
            it = pending_challenges_.erase(it);
        else
            ++it;
    }
    if (pending_challenges_.size() >= config_.max_pending_challenges)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    if (now_unix_seconds == 0 ||
        config_.challenge_lifetime_seconds >
            std::numeric_limits<std::uint64_t>::max() - now_unix_seconds ||
        config_.challenge_lifetime_seconds >
            (std::numeric_limits<std::uint64_t>::max() - monotonic_now) / 1000)
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }

    std::array<std::uint8_t, 16> challenge_random{};
    std::array<std::uint8_t, 32> nonce{};
    if (!common::FillSecureRandomBytes(challenge_random, random_bytes_provider_) ||
        !common::FillSecureRandomBytes(nonce, random_bytes_provider_))
    {
        result.error = IdentityError::EntropyUnavailable;
        return result;
    }

    OwnerTrustedDeviceChallenge challenge;
    challenge.challenge_id = HexEncode(challenge_random);
    challenge.credential_id = credential_id;
    challenge.owner_principal_id_hex = sovereign::ToHex(owner_principal_id.bytes);
    challenge.public_key_fingerprint = Sha256Hex(public_key);
    challenge.nonce_hex = HexEncode(nonce);
    challenge.issued_at_unix_seconds = now_unix_seconds;
    challenge.expires_at_unix_seconds =
        now_unix_seconds + config_.challenge_lifetime_seconds;
    challenge.purpose = purpose;

    const auto purpose_name = PurposeName(purpose);
    if (challenge.challenge_id.empty() ||
        challenge.owner_principal_id_hex.size() != 32 ||
        challenge.public_key_fingerprint.empty() ||
        challenge.nonce_hex.empty() || purpose_name.empty() ||
        pending_challenges_.contains(challenge.challenge_id))
    {
        result.error = IdentityError::CryptoFailure;
        return result;
    }

    // Canonical newline-delimited fields are safe because every field is
    // validated/generated from an ASCII alphabet without embedded newlines.
    // The domain prefix prevents cross-protocol signature reuse.
    std::string payload = "sovereign-owner-trusted-device-v1\n";
    payload += purpose_name + "\n";
    payload += credential_id + "\n";
    payload += challenge.owner_principal_id_hex + "\n";
    payload += challenge.challenge_id + "\n";
    payload += challenge.nonce_hex + "\n";
    payload += std::to_string(challenge.issued_at_unix_seconds) + "\n";
    payload += std::to_string(challenge.expires_at_unix_seconds) + "\n";
    payload += challenge.public_key_fingerprint + "\n";
    challenge.signing_payload = std::move(payload);

    pending_challenges_.emplace(challenge.challenge_id,
        ChallengeState{challenge,
            monotonic_now + config_.challenge_lifetime_seconds * 1000,
            owner_principal_id, public_key});
    result.value = std::move(challenge);
    return result;
}

Result<OwnerTrustedDeviceChallenge>
LocalOwnerTrustedDeviceVerificationProvider::BeginEnrollmentChallenge(
    const std::string& credential_id,
    const PrincipalId& owner_principal_id,
    std::span<const std::uint8_t> device_public_key,
    std::uint64_t now_unix_seconds)
{
    std::lock_guard lock(mutex_);
    Result<OwnerTrustedDeviceChallenge> result;
    if (!open_)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    if (!ValidCredentialId(credential_id) ||
        sovereign::IsNil(owner_principal_id) || !ValidPublicKey(device_public_key))
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    if (store_.Exists(credential_id))
    {
        result.error = IdentityError::AlreadyExists;
        return result;
    }
    auto existing = store_.List();
    if (!existing.Ok())
    {
        result.error = existing.error;
        return result;
    }
    for (const auto& record : existing.value)
    {
        if (std::equal(record.public_key.begin(), record.public_key.end(),
                device_public_key.begin(), device_public_key.end()))
        {
            result.error = IdentityError::AlreadyExists;
            return result;
        }
    }
    std::array<std::uint8_t, 32> key{};
    std::copy(device_public_key.begin(), device_public_key.end(), key.begin());
    return CreateChallenge(OwnerTrustedDeviceChallengePurpose::Enrollment,
        credential_id, owner_principal_id, key, now_unix_seconds);
}

Result<OwnerTrustedDeviceChallenge>
LocalOwnerTrustedDeviceVerificationProvider::BeginVerificationChallenge(
    const std::string& credential_id,
    const PrincipalId& owner_principal_id,
    std::uint64_t now_unix_seconds)
{
    std::lock_guard lock(mutex_);
    Result<OwnerTrustedDeviceChallenge> result;
    if (!open_ || !ValidCredentialId(credential_id) ||
        sovereign::IsNil(owner_principal_id))
    {
        result.error = open_ ? IdentityError::InvalidArgument : IdentityError::StorageFailure;
        return result;
    }
    const auto record = store_.Load(credential_id);
    if (!record.Ok())
    {
        result.error = record.error;
        return result;
    }
    if (record.value.owner_principal_id != owner_principal_id)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    return CreateChallenge(OwnerTrustedDeviceChallengePurpose::Verification,
        credential_id, owner_principal_id, record.value.public_key, now_unix_seconds);
}

Result<LocalOwnerTrustedDeviceVerificationProvider::ChallengeState>
LocalOwnerTrustedDeviceVerificationProvider::TakeChallenge(
    const OwnerVerificationRequest& request,
    OwnerTrustedDeviceChallengePurpose purpose,
    std::uint64_t now_unix_seconds)
{
    Result<ChallengeState> result;
    const auto it = pending_challenges_.find(request.challenge_id);
    if (it == pending_challenges_.end())
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }
    auto state = std::move(it->second);
    pending_challenges_.erase(it); // Consume before checking proof; no retry/replay.
    if (state.challenge.credential_id != request.credential_id ||
        state.challenge.purpose != purpose ||
        state.challenge.expires_at_unix_seconds <= now_unix_seconds ||
        state.expires_monotonic_milliseconds <= MonotonicMilliseconds())
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }
    result.value = std::move(state);
    return result;
}

bool LocalOwnerTrustedDeviceVerificationProvider::VerifySignature(
    const ChallengeState& challenge,
    std::span<const std::uint8_t> signature) const
{
    return VerifyEd25519(challenge.public_key,
        challenge.challenge.signing_payload, signature);
}

Result<void> LocalOwnerTrustedDeviceVerificationProvider::Enroll(
    const OwnerVerificationRequest& request,
    std::uint64_t now_unix_seconds)
{
    std::lock_guard lock(mutex_);
    Result<void> result;
    if (!open_)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    auto challenge = TakeChallenge(request,
        OwnerTrustedDeviceChallengePurpose::Enrollment, now_unix_seconds);
    if (!challenge.Ok())
    {
        result.error = challenge.error;
        return result;
    }
    if (!VerifySignature(challenge.value, request.proof))
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }
    OwnerTrustedDeviceRecord record;
    record.credential_id = request.credential_id;
    record.owner_principal_id = challenge.value.owner_principal_id;
    record.public_key = challenge.value.public_key;
    record.created_unix_seconds = now_unix_seconds;
    return store_.Store(record);
}

Result<OwnerVerificationEvidence>
LocalOwnerTrustedDeviceVerificationProvider::Verify(
    const OwnerVerificationRequest& request)
{
    std::lock_guard lock(mutex_);
    Result<OwnerVerificationEvidence> result;
    if (!open_)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    const auto now = NowUnixSeconds();
    auto challenge = TakeChallenge(request,
        OwnerTrustedDeviceChallengePurpose::Verification, now);
    if (!challenge.Ok())
    {
        result.error = challenge.error;
        return result;
    }
    const auto record = store_.Load(request.credential_id);
    if (!record.Ok() ||
        record.value.owner_principal_id != challenge.value.owner_principal_id ||
        record.value.public_key != challenge.value.public_key)
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }
    if (!VerifySignature(challenge.value, request.proof))
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }
    if (config_.evidence_lifetime_seconds >
        std::numeric_limits<std::uint64_t>::max() - now)
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    result.value = OwnerVerificationEvidence{
        .method = OwnerVerificationMethod::TrustedDevice,
        .credential_id = request.credential_id,
        .verified_at_unix_seconds = now,
        .expires_at_unix_seconds = now + config_.evidence_lifetime_seconds,
        .assurance_version = "ed25519-device-possession-v1",
        .event_id = challenge.value.challenge.challenge_id};
    return result;
}

bool LocalOwnerTrustedDeviceVerificationProvider::IsCredentialActive(
    const std::string& credential_id) const
{
    return store_.Exists(credential_id);
}

bool LocalOwnerTrustedDeviceVerificationProvider::IsCredentialBoundToPrincipal(
    const std::string& credential_id,
    const PrincipalId& owner_principal_id) const
{
    const auto record = store_.Load(credential_id);
    return record.Ok() && record.value.owner_principal_id == owner_principal_id;
}

Result<void> LocalOwnerTrustedDeviceVerificationProvider::RevokeCredential(
    const std::string& credential_id)
{
    std::lock_guard lock(mutex_);
    Result<void> result;
    if (!open_)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    for (auto it = pending_challenges_.begin(); it != pending_challenges_.end();)
    {
        if (it->second.challenge.credential_id == credential_id)
            it = pending_challenges_.erase(it);
        else
            ++it;
    }
    return store_.Revoke(credential_id);
}

} // namespace sovereign::identity
