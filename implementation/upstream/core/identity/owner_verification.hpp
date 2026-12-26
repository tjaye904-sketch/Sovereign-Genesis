#pragma once

#include "identity_types.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace sovereign::identity
{

enum class OwnerVerificationMethod : std::uint8_t
{
    LocalFace = 1,
    TrustedDevice = 2
};

// Proof bytes are borrowed for the duration of Verify only. Providers must not
// retain them. Face providers receive transient image data; device providers
// receive a challenge response. Core never interprets or persists proof bytes.
struct OwnerVerificationRequest
{
    std::string credential_id;
    std::string challenge_id;
    std::span<const std::uint8_t> proof;
};

struct OwnerVerificationEvidence
{
    OwnerVerificationMethod method{OwnerVerificationMethod::LocalFace};
    std::string credential_id;
    std::uint64_t verified_at_unix_seconds{0};
    std::uint64_t expires_at_unix_seconds{0};
    std::string assurance_version;
    std::string event_id;
};

// A separately registered provider owns the method-specific cryptographic or
// biometric checks, enrollment and credential revocation. IdentityService is
// the only issuer of Owner sessions and checks provider activity on each use.
class OwnerVerificationProvider
{
public:
    virtual ~OwnerVerificationProvider() = default;
    [[nodiscard]] virtual OwnerVerificationMethod Method() const noexcept = 0;
    [[nodiscard]] virtual Result<OwnerVerificationEvidence> Verify(
        const OwnerVerificationRequest& request) = 0;
    [[nodiscard]] virtual bool IsCredentialActive(
        const std::string& credential_id) const = 0;
    [[nodiscard]] virtual bool IsCredentialBoundToPrincipal(
        const std::string& credential_id, const PrincipalId& principal_id) const
    {
        static_cast<void>(principal_id);
        return IsCredentialActive(credential_id);
    }
};

enum class OwnerFaceChallengePurpose : std::uint8_t
{
    Enrollment = 1,
    Verification = 2
};

enum class OwnerFaceAction : std::uint8_t
{
    TurnScreenLeft = 1,
    TurnScreenRight = 2,
    TiltUp = 3,
    TiltDown = 4
};

struct OwnerFaceChallenge
{
    std::string challenge_id;
    std::string credential_id;
    std::vector<OwnerFaceAction> actions;
    std::uint64_t expires_at_unix_seconds{0};
    OwnerFaceChallengePurpose purpose{OwnerFaceChallengePurpose::Verification};
};

class OwnerFaceVerificationProvider : public OwnerVerificationProvider
{
public:
    [[nodiscard]] virtual Result<OwnerFaceChallenge> BeginChallenge(
        OwnerFaceChallengePurpose purpose,
        const std::string& credential_id,
        std::uint64_t now_unix_seconds) = 0;
    [[nodiscard]] virtual Result<void> Enroll(
        const OwnerVerificationRequest& request,
        std::uint64_t now_unix_seconds) = 0;
    [[nodiscard]] virtual Result<void> RevokeCredential(
        const std::string& credential_id) = 0;
};

enum class OwnerTrustedDeviceChallengePurpose : std::uint8_t
{
    Enrollment = 1,
    Verification = 2
};

struct OwnerTrustedDeviceChallenge
{
    std::string challenge_id;
    std::string credential_id;
    std::string owner_principal_id_hex;
    std::string public_key_fingerprint;
    std::string nonce_hex;
    // The exact domain-separated UTF-8 payload the paired device must sign.
    std::string signing_payload;
    std::uint64_t issued_at_unix_seconds{0};
    std::uint64_t expires_at_unix_seconds{0};
    OwnerTrustedDeviceChallengePurpose purpose{
        OwnerTrustedDeviceChallengePurpose::Verification};
};

class OwnerTrustedDeviceVerificationProvider : public OwnerVerificationProvider
{
public:
    [[nodiscard]] virtual Result<OwnerTrustedDeviceChallenge> BeginEnrollmentChallenge(
        const std::string& credential_id,
        const PrincipalId& owner_principal_id,
        std::span<const std::uint8_t> device_public_key,
        std::uint64_t now_unix_seconds) = 0;
    [[nodiscard]] virtual Result<OwnerTrustedDeviceChallenge> BeginVerificationChallenge(
        const std::string& credential_id,
        const PrincipalId& owner_principal_id,
        std::uint64_t now_unix_seconds) = 0;
    [[nodiscard]] virtual bool IsCredentialBoundToPrincipal(
        const std::string& credential_id,
        const PrincipalId& owner_principal_id) const override = 0;
    [[nodiscard]] virtual Result<void> Enroll(
        const OwnerVerificationRequest& request,
        std::uint64_t now_unix_seconds) = 0;
    [[nodiscard]] virtual Result<void> RevokeCredential(
        const std::string& credential_id) = 0;
};


} // namespace sovereign::identity
