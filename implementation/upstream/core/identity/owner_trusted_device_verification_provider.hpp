#pragma once

#include "owner_trusted_device_store.hpp"
#include "owner_verification.hpp"
#include "../common/secure_random.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>

namespace sovereign::identity
{

struct OwnerTrustedDeviceVerificationConfig
{
    std::uint64_t challenge_lifetime_seconds{60};
    std::uint64_t evidence_lifetime_seconds{90};
    std::size_t max_pending_challenges{32};
};

class LocalOwnerTrustedDeviceVerificationProvider final
    : public OwnerTrustedDeviceVerificationProvider
{
public:
    using ClockProvider = std::function<std::uint64_t()>;
    using MonotonicClockProvider = std::function<std::uint64_t()>;

    LocalOwnerTrustedDeviceVerificationProvider(
        OwnerTrustedDeviceStore& store,
        OwnerTrustedDeviceVerificationConfig config = {},
        common::SecureRandomBytesProvider random_bytes_provider = nullptr,
        ClockProvider clock_provider = {},
        MonotonicClockProvider monotonic_clock_provider = {});

    [[nodiscard]] IdentityError Open();
    [[nodiscard]] OwnerVerificationMethod Method() const noexcept override;
    [[nodiscard]] Result<OwnerTrustedDeviceChallenge> BeginEnrollmentChallenge(
        const std::string& credential_id,
        const PrincipalId& owner_principal_id,
        std::span<const std::uint8_t> device_public_key,
        std::uint64_t now_unix_seconds) override;
    [[nodiscard]] Result<OwnerTrustedDeviceChallenge> BeginVerificationChallenge(
        const std::string& credential_id,
        const PrincipalId& owner_principal_id,
        std::uint64_t now_unix_seconds) override;
    [[nodiscard]] bool IsCredentialBoundToPrincipal(
        const std::string& credential_id,
        const PrincipalId& owner_principal_id) const override;
    [[nodiscard]] Result<void> Enroll(
        const OwnerVerificationRequest& request,
        std::uint64_t now_unix_seconds) override;
    [[nodiscard]] Result<OwnerVerificationEvidence> Verify(
        const OwnerVerificationRequest& request) override;
    [[nodiscard]] bool IsCredentialActive(
        const std::string& credential_id) const override;
    [[nodiscard]] Result<void> RevokeCredential(
        const std::string& credential_id) override;

private:
    struct ChallengeState
    {
        OwnerTrustedDeviceChallenge challenge;
        std::uint64_t expires_monotonic_milliseconds{0};
        PrincipalId owner_principal_id{};
        std::array<std::uint8_t, 32> public_key{};
    };

    [[nodiscard]] Result<OwnerTrustedDeviceChallenge> CreateChallenge(
        OwnerTrustedDeviceChallengePurpose purpose,
        const std::string& credential_id,
        const PrincipalId& owner_principal_id,
        const std::array<std::uint8_t, 32>& public_key,
        std::uint64_t now_unix_seconds);
    [[nodiscard]] Result<ChallengeState> TakeChallenge(
        const OwnerVerificationRequest& request,
        OwnerTrustedDeviceChallengePurpose purpose,
        std::uint64_t now_unix_seconds);
    [[nodiscard]] bool VerifySignature(
        const ChallengeState& challenge,
        std::span<const std::uint8_t> signature) const;
    [[nodiscard]] std::uint64_t NowUnixSeconds() const;
    [[nodiscard]] std::uint64_t MonotonicMilliseconds() const;
    [[nodiscard]] static bool ValidCredentialId(const std::string& id);

    OwnerTrustedDeviceStore& store_;
    OwnerTrustedDeviceVerificationConfig config_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
    ClockProvider clock_provider_;
    MonotonicClockProvider monotonic_clock_provider_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, ChallengeState> pending_challenges_;
    bool open_{false};
};

} // namespace sovereign::identity
