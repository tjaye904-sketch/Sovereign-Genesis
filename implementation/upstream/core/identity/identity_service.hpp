#pragma once

#include "identity_config.hpp"
#include "identity_store.hpp"
#include "owner_verification.hpp"
#include "identity_totp.hpp"
#include "identity_types.hpp"
#include "../audit/audit_log.hpp"

#include <string>

namespace sovereign::identity
{

class IdentityService
{
public:
    IdentityService(
        IdentityStore& store, IdentityConfig config,
        totp::RandomBytesProvider totp_random_bytes_provider = nullptr,
        common::SecureRandomBytesProvider secure_random_bytes_provider = nullptr,
        OwnerVerificationProvider* face_verification_provider = nullptr,
        OwnerVerificationProvider* trusted_device_verification_provider = nullptr,
        audit::AuditLog* audit_log = nullptr);

    Result<PrincipalId> BootstrapOwner(
        const std::string& display_name,
        const std::string& secret);

    // Local recovery only: the CLI must enforce service-account OS authorization.
    Result<Principal> GetOwnerForRecovery() const;
    // The existing Owner identity and roles remain unchanged.
    Result<PrincipalId> ResetOwnerCredentialForRecovery(
        const std::string& expected_display_name,
        const std::string& new_secret);

    Result<PrincipalId> CreateOperator(
        const SessionId& owner_session,
        const std::string& display_name,
        const std::string& secret);

    Result<PrincipalId> CreateServicePrincipal(
        const SessionId& owner_session,
        const std::string& display_name);

    Result<PrincipalId> CreateMachinePrincipal(
        const SessionId& owner_session,
        const std::string& display_name);

    Result<Principal> GetPrincipal(const PrincipalId& id) const;
    Result<std::vector<Principal>> ListPrincipals(
        const SessionId& requester_session) const;

    Result<void> SetPrincipalStatus(
        const SessionId& owner_session,
        const PrincipalId& id,
        PrincipalStatus status);

    Result<void> AssignRole(
        const SessionId& owner_session,
        const PrincipalId& id,
        const std::string& role);

    Result<void> RevokeRole(
        const SessionId& owner_session,
        const PrincipalId& id,
        const std::string& role);

    Result<std::vector<std::string>> GetRoles(const PrincipalId& id) const;

    Result<Session> Authenticate(
        const std::string& display_name,
        const std::string& secret);

    // Each method independently authenticates the same Owner principal.
    // The provider verifies method-specific proof; Core alone issues the session.
    Result<Session> AuthenticateOwnerWithMethod(
        OwnerVerificationMethod method,
        const OwnerVerificationRequest& request);

    // Enrollment and revocation are gated by an already-active Owner session.
    // A verification challenge is public to request but cannot issue a session.
    Result<void> CheckOwnerFaceVerificationCredential(
        const std::string& credential_id) const;
    Result<OwnerFaceChallenge> BeginOwnerFaceVerificationChallenge(
        const std::string& credential_id);
    Result<OwnerFaceChallenge> BeginOwnerFaceEnrollmentChallenge(
        const SessionId& owner_session,
        const std::string& credential_id);
    Result<void> EnrollOwnerFace(
        const SessionId& owner_session,
        const OwnerVerificationRequest& request);
    Result<void> RevokeOwnerFaceCredential(
        const SessionId& owner_session,
        const std::string& credential_id);

    // Trusted-device pairing is a separate Owner-authorized ceremony. The
    // paired device supplies its own Ed25519 public key; its private key never
    // enters Core. Verification challenges are public, fresh and one-shot.
    Result<OwnerTrustedDeviceChallenge> BeginOwnerTrustedDeviceVerificationChallenge(
        const std::string& credential_id);
    Result<OwnerTrustedDeviceChallenge> BeginOwnerTrustedDeviceEnrollmentChallenge(
        const SessionId& owner_session,
        const std::string& credential_id,
        std::span<const std::uint8_t> device_public_key);
    Result<void> EnrollOwnerTrustedDevice(
        const SessionId& owner_session,
        const OwnerVerificationRequest& request);
    Result<void> RevokeOwnerTrustedDeviceCredential(
        const SessionId& owner_session,
        const std::string& credential_id);

    Result<Session> ValidateSession(const SessionId& session_id) const;
    Result<Session> RefreshSession(const SessionId& session_id);
    Result<void> RevokeSession(const SessionId& session_id);
    Result<std::vector<Session>> ListSessions(const PrincipalId& id) const;

    Result<void> ChangeCredential(
        const SessionId& session,
        const std::string& current_secret,
        const std::string& new_secret);

    // Milestone C — MFA scaffolding (public; login path unchanged until enrolled)
    struct MfaStatus
    {
        bool totp_enrolled{false};
        bool step_up_required_for_execute{false};
    };
    Result<MfaStatus> GetMfaStatus(const PrincipalId& id) const;
    Result<std::string> BeginTotpEnrollment(const SessionId& session);
    Result<void> ConfirmTotpEnrollment(const SessionId& session, const std::string& code);
    Result<Session> AuthenticateWithMfa(
        const std::string& display_name,
        const std::string& secret,
        const std::string& totp_code);

    // C.3 recovery + step-up
    Result<std::vector<std::string>> GenerateRecoveryCodes(const SessionId& session);
    Result<void> ConsumeRecoveryCode(const PrincipalId& id, const std::string& code);
    Result<void> VerifyStepUp(
        const SessionId& session, const std::string& totp_or_recovery);

private:
    Result<Session> RequireActiveOwnerSession(const SessionId& session_id) const;
    Result<PrincipalId> NewPrincipalId() const;
    Result<SessionId> NewSessionId() const;
    static std::uint64_t NowUnixSeconds();

    IdentityStore& store_;
    IdentityConfig config_;
    totp::RandomBytesProvider totp_random_bytes_provider_{nullptr};
    common::SecureRandomBytesProvider secure_random_bytes_provider_{nullptr};
    OwnerVerificationProvider* face_verification_provider_{nullptr};
    OwnerVerificationProvider* trusted_device_verification_provider_{nullptr};
    audit::AuditLog* audit_log_{nullptr};
};

} // namespace sovereign::identity
