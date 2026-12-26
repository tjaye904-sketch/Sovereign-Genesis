#include "identity_service.hpp"
#include "identity_totp.hpp"
#include "identity_verifier.hpp"

#include <algorithm>
#include <chrono>
#include <functional>

namespace sovereign::identity
{
namespace
{

template <typename Id>
Result<Id> RandomId(common::SecureRandomBytesProvider provider)
{
    Result<Id> result;
    if (!common::FillSecureRandomBytes(result.value.bytes, provider))
    {
        result.error = IdentityError::EntropyUnavailable;
    }
    return result;
}

} // namespace

IdentityService::IdentityService(
    IdentityStore& store, IdentityConfig config,
    totp::RandomBytesProvider totp_random_bytes_provider,
    common::SecureRandomBytesProvider secure_random_bytes_provider,
    OwnerVerificationProvider* face_verification_provider,
    OwnerVerificationProvider* trusted_device_verification_provider,
    audit::AuditLog* audit_log)
    : store_(store)
    , config_(std::move(config))
    , totp_random_bytes_provider_(totp_random_bytes_provider)
    , secure_random_bytes_provider_(secure_random_bytes_provider)
    , face_verification_provider_(face_verification_provider)
    , trusted_device_verification_provider_(trusted_device_verification_provider)
    , audit_log_(audit_log)
{
}

Result<PrincipalId> IdentityService::NewPrincipalId() const
{
    return RandomId<PrincipalId>(secure_random_bytes_provider_);
}

Result<SessionId> IdentityService::NewSessionId() const
{
    return RandomId<SessionId>(secure_random_bytes_provider_);
}

std::uint64_t IdentityService::NowUnixSeconds()
{
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(now).count());
}

Result<PrincipalId> IdentityService::BootstrapOwner(
    const std::string& display_name,
    const std::string& secret)
{
    Result<PrincipalId> result;
    if (display_name.empty() || secret.empty())
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }

    auto existing = store_.FindOwner();
    if (!existing.Ok())
    {
        result.error = existing.error;
        return result;
    }
    if (existing.value.has_value())
    {
        result.error = IdentityError::AlreadyBootstrapped;
        return result;
    }

    const auto owner_id = NewPrincipalId();
    if (!owner_id.Ok())
    {
        result.error = owner_id.error;
        return result;
    }
    auto verifier = HashSecret(secret, secure_random_bytes_provider_);
    if (!verifier.Ok())
    {
        result.error = verifier.error;
        return result;
    }

    const auto now = NowUnixSeconds();
    Principal owner{
        .id = owner_id.value,
        .kind = PrincipalKind::Owner,
        .status = PrincipalStatus::Active,
        .display_name = display_name,
        .created_unix_seconds = now,
        .updated_unix_seconds = now};

    auto inserted = store_.InsertPrincipal(owner);
    if (!inserted.Ok())
    {
        result.error = inserted.error;
        return result;
    }

    auto cred = store_.SetCredentialVerifier(
        owner.id,
        CredentialType::LocalSecret,
        std::move(verifier.value));
    if (!cred.Ok())
    {
        result.error = cred.error;
        return result;
    }

    static_cast<void>(store_.AssignRole(owner.id, kRoleOwner));
    result.value = owner.id;
    return result;
}

Result<Principal> IdentityService::GetOwnerForRecovery() const
{
    Result<Principal> result;
    const auto owner = store_.FindOwner();
    if (!owner.Ok())
    {
        result.error = owner.error;
        return result;
    }
    if (!owner.value.has_value())
    {
        result.error = IdentityError::NotBootstrapped;
        return result;
    }
    result.value = *owner.value;
    return result;
}

Result<PrincipalId> IdentityService::ResetOwnerCredentialForRecovery(
    const std::string& expected_display_name,
    const std::string& new_secret)
{
    Result<PrincipalId> result;
    if (expected_display_name.empty() || new_secret.empty())
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }

    const auto owner = store_.FindOwner();
    if (!owner.Ok())
    {
        result.error = owner.error;
        return result;
    }
    if (!owner.value.has_value())
    {
        result.error = IdentityError::NotBootstrapped;
        return result;
    }
    if (owner.value->display_name != expected_display_name ||
        owner.value->status != PrincipalStatus::Active)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }

    auto verifier = HashSecret(new_secret, secure_random_bytes_provider_);
    if (!verifier.Ok())
    {
        result.error = verifier.error;
        return result;
    }

    // Revoke sessions first. If verifier persistence then fails, the old
    // credential remains valid but all existing sessions are safely revoked.
    const auto revoked = store_.RevokeAllSessions(owner.value->id);
    if (!revoked.Ok())
    {
        result.error = revoked.error;
        return result;
    }
    const auto updated = store_.SetCredentialVerifier(
        owner.value->id, CredentialType::LocalSecret, std::move(verifier.value));
    if (!updated.Ok())
    {
        result.error = updated.error;
        return result;
    }

    result.value = owner.value->id;
    return result;
}

Result<Session> IdentityService::RequireActiveOwnerSession(
    const SessionId& session_id) const
{
    auto session = ValidateSession(session_id);
    if (!session.Ok())
    {
        return session;
    }
    auto principal = store_.GetPrincipal(session.value.principal_id);
    if (!principal.Ok())
    {
        Result<Session> result;
        result.error = principal.error;
        return result;
    }
    if (principal.value.kind != PrincipalKind::Owner)
    {
        Result<Session> result;
        result.error = IdentityError::Unauthorized;
        return result;
    }
    return session;
}

Result<PrincipalId> IdentityService::CreateOperator(
    const SessionId& owner_session,
    const std::string& display_name,
    const std::string& secret)
{
    Result<PrincipalId> result;
    auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    if (display_name.empty() || secret.empty())
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }

    const auto principal_id = NewPrincipalId();
    if (!principal_id.Ok())
    {
        result.error = principal_id.error;
        return result;
    }
    auto credential_verifier = HashSecret(secret, secure_random_bytes_provider_);
    if (!credential_verifier.Ok())
    {
        result.error = credential_verifier.error;
        return result;
    }

    const auto now = NowUnixSeconds();
    Principal op{
        .id = principal_id.value,
        .kind = PrincipalKind::Operator,
        .status = PrincipalStatus::Active,
        .display_name = display_name,
        .created_unix_seconds = now,
        .updated_unix_seconds = now};

    auto inserted = store_.InsertPrincipal(op);
    if (!inserted.Ok())
    {
        result.error = inserted.error;
        return result;
    }
    auto cred = store_.SetCredentialVerifier(
        op.id,
        CredentialType::LocalSecret,
        std::move(credential_verifier.value));
    if (!cred.Ok())
    {
        result.error = cred.error;
        return result;
    }
    static_cast<void>(store_.AssignRole(op.id, kRoleOperator));
    result.value = op.id;
    return result;
}


Result<PrincipalId> IdentityService::CreateServicePrincipal(
    const SessionId& owner_session,
    const std::string& display_name)
{
    Result<PrincipalId> result;
    auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    if (display_name.empty())
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    const auto principal_id = NewPrincipalId();
    if (!principal_id.Ok())
    {
        result.error = principal_id.error;
        return result;
    }
    const auto now = NowUnixSeconds();
    Principal svc{
        .id = principal_id.value,
        .kind = PrincipalKind::Service,
        .status = PrincipalStatus::Active,
        .display_name = display_name,
        .created_unix_seconds = now,
        .updated_unix_seconds = now};
    auto inserted = store_.InsertPrincipal(svc);
    if (!inserted.Ok())
    {
        result.error = inserted.error;
        return result;
    }
    static_cast<void>(store_.AssignRole(svc.id, kRoleService));
    result.value = svc.id;
    return result;
}

Result<PrincipalId> IdentityService::CreateMachinePrincipal(
    const SessionId& owner_session,
    const std::string& display_name)
{
    Result<PrincipalId> result;
    auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    if (display_name.empty())
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    const auto principal_id = NewPrincipalId();
    if (!principal_id.Ok())
    {
        result.error = principal_id.error;
        return result;
    }
    const auto now = NowUnixSeconds();
    Principal dev{
        .id = principal_id.value,
        .kind = PrincipalKind::Device,
        .status = PrincipalStatus::Active,
        .display_name = display_name,
        .created_unix_seconds = now,
        .updated_unix_seconds = now};
    auto inserted = store_.InsertPrincipal(dev);
    if (!inserted.Ok())
    {
        result.error = inserted.error;
        return result;
    }
    // Machines carry operator-class access only when roles assigned explicitly
    result.value = dev.id;
    return result;
}

Result<Principal> IdentityService::GetPrincipal(const PrincipalId& id) const
{
    return store_.GetPrincipal(id);
}

Result<std::vector<Principal>> IdentityService::ListPrincipals(
    const SessionId& requester_session) const
{
    Result<std::vector<Principal>> result;
    auto session = ValidateSession(requester_session);
    if (!session.Ok())
    {
        result.error = session.error;
        return result;
    }
    return store_.ListPrincipals();
}

Result<void> IdentityService::SetPrincipalStatus(
    const SessionId& owner_session,
    const PrincipalId& id,
    PrincipalStatus status)
{
    Result<void> result;
    auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    auto updated = store_.UpdatePrincipalStatus(id, status);
    if (!updated.Ok())
    {
        return updated;
    }
    if (status == PrincipalStatus::Suspended ||
        status == PrincipalStatus::Revoked)
    {
        static_cast<void>(store_.RevokeAllSessions(id));
    }
    return result;
}

Result<void> IdentityService::AssignRole(
    const SessionId& owner_session,
    const PrincipalId& id,
    const std::string& role)
{
    Result<void> result;
    auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    return store_.AssignRole(id, role);
}

Result<void> IdentityService::RevokeRole(
    const SessionId& owner_session,
    const PrincipalId& id,
    const std::string& role)
{
    Result<void> result;
    auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    return store_.RevokeRole(id, role);
}

Result<std::vector<std::string>> IdentityService::GetRoles(
    const PrincipalId& id) const
{
    return store_.GetRoles(id);
}

Result<Session> IdentityService::Authenticate(
    const std::string& display_name,
    const std::string& secret)
{
    Result<Session> result;
    if (display_name.empty() || secret.empty())
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }

    auto principals = store_.ListPrincipals();
    if (!principals.Ok())
    {
        result.error = principals.error;
        return result;
    }

    const Principal* match = nullptr;
    for (const auto& p : principals.value)
    {
        if (p.display_name == display_name)
        {
            match = &p;
            break;
        }
    }
    if (match == nullptr)
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }
    if (match->status == PrincipalStatus::Suspended)
    {
        result.error = IdentityError::PrincipalSuspended;
        return result;
    }
    if (match->status == PrincipalStatus::Revoked)
    {
        result.error = IdentityError::PrincipalRevoked;
        return result;
    }

    auto verifier = store_.GetCredentialVerifier(
        match->id,
        CredentialType::LocalSecret);
    if (!verifier.Ok() || !VerifySecret(verifier.value, secret))
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }

    if (config_.require_mfa_on_login)
    {
        auto st = GetMfaStatus(match->id);
        if (st.Ok() && st.value.totp_enrolled)
        {
            result.error = IdentityError::MfaRequired;
            return result;
        }
    }

    const auto session_id = NewSessionId();
    if (!session_id.Ok())
    {
        result.error = session_id.error;
        return result;
    }
    const auto now = NowUnixSeconds();
    Session session{
        .id = session_id.value,
        .principal_id = match->id,
        .status = SessionStatus::Active,
        .issued_unix_seconds = now,
        .last_activity_unix_seconds = now,
        .expires_unix_seconds = now + config_.session_lifetime_seconds,
        .origin_label = "local",
        .auth_method = CredentialType::LocalSecret,
        .auth_credential_id = {},
        .auth_assurance_version = {},
        .auth_event_id = {},
        .verification_expires_unix_seconds = 0};

    auto inserted = store_.InsertSession(session);
    if (!inserted.Ok())
    {
        result.error = inserted.error;
        return result;
    }
    result.value = session;
    return result;
}

Result<Session> IdentityService::AuthenticateOwnerWithMethod(
    OwnerVerificationMethod method,
    const OwnerVerificationRequest& request)
{
    Result<Session> result;
    const auto record_attempt = [&](bool succeeded, IdentityError outcome,
                                    const PrincipalId& actor = PrincipalId{}) -> bool {
        if (audit_log_ == nullptr)
            return true;
        audit::AuditEntry entry;
        entry.category = "identity";
        entry.action = succeeded ? "owner_verification_succeeded" : "owner_verification_failed";
        entry.actor = actor;
        entry.subject = request.credential_id.empty() ? "unresolved" : request.credential_id;
        const char* method_name = method == OwnerVerificationMethod::LocalFace ? "local_face" :
            method == OwnerVerificationMethod::TrustedDevice ? "trusted_device" : "unknown";
        entry.detail = std::string("method=") + method_name +
            ";outcome=" + IdentityErrorToString(outcome);
        return audit_log_->Append(entry).Ok();
    };
    const auto fail = [&](IdentityError error, const PrincipalId& actor = PrincipalId{}) {
        result.error = record_attempt(false, error, actor) ? error : IdentityError::StorageFailure;
        return result;
    };
    OwnerVerificationProvider* provider = nullptr;
    CredentialType auth_method = CredentialType::OwnerFaceVerification;
    const char* origin = nullptr;

    switch (method)
    {
        case OwnerVerificationMethod::LocalFace:
            provider = face_verification_provider_;
            auth_method = CredentialType::OwnerFaceVerification;
            origin = "owner-face";
            break;
        case OwnerVerificationMethod::TrustedDevice:
            provider = trusted_device_verification_provider_;
            auth_method = CredentialType::TrustedDeviceVerification;
            origin = "owner-trusted-device";
            break;
        default:
            return fail(IdentityError::InvalidArgument);
    }

    if (provider == nullptr || provider->Method() != method ||
        request.credential_id.empty() || request.proof.empty() ||
        (method == OwnerVerificationMethod::TrustedDevice &&
         request.challenge_id.empty()))
    {
        return fail(IdentityError::InvalidArgument);
    }

    auto evidence = provider->Verify(request);
    if (!evidence.Ok())
    {
        return fail(evidence.error);
    }

    const auto now = NowUnixSeconds();
    if (evidence.value.method != method ||
        evidence.value.credential_id != request.credential_id ||
        evidence.value.credential_id.empty() ||
        evidence.value.assurance_version.empty() ||
        evidence.value.event_id.empty() ||
        (evidence.value.verified_at_unix_seconds > now &&
         evidence.value.verified_at_unix_seconds - now > 5) ||
        (evidence.value.verified_at_unix_seconds <= now &&
         now - evidence.value.verified_at_unix_seconds > 30) ||
        evidence.value.expires_at_unix_seconds <= now ||
        evidence.value.expires_at_unix_seconds >
            now + config_.session_lifetime_seconds ||
        !provider->IsCredentialActive(evidence.value.credential_id))
    {
        return fail(IdentityError::InvalidCredential);
    }

    const auto owner = store_.FindOwner();
    if (!owner.Ok())
    {
        return fail(owner.error);
    }
    if (!owner.value.has_value())
        return fail(IdentityError::NotBootstrapped);
    if (owner.value->status == PrincipalStatus::Suspended)
        return fail(IdentityError::PrincipalSuspended);
    if (owner.value->status == PrincipalStatus::Revoked)
        return fail(IdentityError::PrincipalRevoked);

    const auto roles = store_.GetRoles(owner.value->id);
    if (!roles.Ok())
    {
        return fail(roles.error, owner.value->id);
    }
    if (std::find(roles.value.begin(), roles.value.end(), kRoleOwner) ==
        roles.value.end())
        return fail(IdentityError::Unauthorized, owner.value->id);
    if (method == OwnerVerificationMethod::TrustedDevice &&
        !provider->IsCredentialBoundToPrincipal(request.credential_id, owner.value->id))
        return fail(IdentityError::InvalidCredential, owner.value->id);

    const auto session_id = NewSessionId();
    if (!session_id.Ok())
    {
        return fail(session_id.error, owner.value->id);
    }

    Session session{
        .id = session_id.value,
        .principal_id = owner.value->id,
        .status = SessionStatus::Active,
        .issued_unix_seconds = now,
        .last_activity_unix_seconds = now,
        .expires_unix_seconds = std::min(
            now + config_.session_lifetime_seconds,
            evidence.value.expires_at_unix_seconds),
        .origin_label = origin,
        .auth_method = auth_method,
        .auth_credential_id = evidence.value.credential_id,
        .auth_assurance_version = evidence.value.assurance_version,
        .auth_event_id = evidence.value.event_id,
        .verification_expires_unix_seconds =
            evidence.value.expires_at_unix_seconds};

    const auto inserted = store_.InsertSession(session);
    if (!inserted.Ok())
    {
        return fail(inserted.error, owner.value->id);
    }
    if (!record_attempt(true, IdentityError::Ok, owner.value->id))
    {
        session.status = SessionStatus::Revoked;
        static_cast<void>(store_.UpdateSession(session));
        result.error = IdentityError::StorageFailure;
        return result;
    }
    result.value = session;
    return result;
}

Result<void> IdentityService::CheckOwnerFaceVerificationCredential(
    const std::string& credential_id) const
{
    Result<void> result;
    const auto* provider = dynamic_cast<const OwnerFaceVerificationProvider*>(
        face_verification_provider_);
    if (provider == nullptr || provider->Method() != OwnerVerificationMethod::LocalFace ||
        credential_id.empty() || credential_id.size() > 64 ||
        !provider->IsCredentialActive(credential_id))
    {
        result.error = IdentityError::Unauthorized;
    }
    return result;
}

Result<OwnerFaceChallenge> IdentityService::BeginOwnerFaceVerificationChallenge(
    const std::string& credential_id)
{
    Result<OwnerFaceChallenge> result;
    auto* provider = dynamic_cast<OwnerFaceVerificationProvider*>(face_verification_provider_);
    if (provider == nullptr || provider->Method() != OwnerVerificationMethod::LocalFace)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    return provider->BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential_id, NowUnixSeconds());
}

Result<OwnerFaceChallenge> IdentityService::BeginOwnerFaceEnrollmentChallenge(
    const SessionId& owner_session,
    const std::string& credential_id)
{
    Result<OwnerFaceChallenge> result;
    const auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    auto* provider = dynamic_cast<OwnerFaceVerificationProvider*>(face_verification_provider_);
    if (provider == nullptr || provider->Method() != OwnerVerificationMethod::LocalFace)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    return provider->BeginChallenge(
        OwnerFaceChallengePurpose::Enrollment, credential_id, NowUnixSeconds());
}

Result<void> IdentityService::EnrollOwnerFace(
    const SessionId& owner_session,
    const OwnerVerificationRequest& request)
{
    Result<void> result;
    const auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    auto* provider = dynamic_cast<OwnerFaceVerificationProvider*>(face_verification_provider_);
    if (provider == nullptr || provider->Method() != OwnerVerificationMethod::LocalFace)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    if (audit_log_ == nullptr)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }

    const auto enrolled = provider->Enroll(request, NowUnixSeconds());
    const auto record_event = [&](bool succeeded, IdentityError outcome) {
        if (audit_log_ == nullptr)
            return false;
        audit::AuditEntry entry;
        entry.category = "identity";
        entry.action = succeeded
            ? "owner_face_enrollment_succeeded" : "owner_face_enrollment_failed";
        entry.actor = gate.value.principal_id;
        entry.subject = request.credential_id.empty() ? "unresolved" : request.credential_id;
        entry.detail = std::string("method=local_face;outcome=") +
            IdentityErrorToString(outcome);
        return audit_log_->Append(entry).Ok();
    };
    if (!enrolled.Ok())
    {
        result.error = record_event(false, enrolled.error)
            ? enrolled.error : IdentityError::StorageFailure;
        return result;
    }
    if (!record_event(true, IdentityError::Ok))
    {
        static_cast<void>(provider->RevokeCredential(request.credential_id));
        result.error = IdentityError::StorageFailure;
        return result;
    }
    return result;
}

Result<void> IdentityService::RevokeOwnerFaceCredential(
    const SessionId& owner_session,
    const std::string& credential_id)
{
    Result<void> result;
    const auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    auto* provider = dynamic_cast<OwnerFaceVerificationProvider*>(face_verification_provider_);
    if (provider == nullptr || provider->Method() != OwnerVerificationMethod::LocalFace)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }

    const auto revoked = provider->RevokeCredential(credential_id);
    const auto record_event = [&](bool succeeded, IdentityError outcome) {
        if (audit_log_ == nullptr)
            return false;
        audit::AuditEntry entry;
        entry.category = "identity";
        entry.action = succeeded
            ? "owner_face_credential_revoked" : "owner_face_credential_revoke_failed";
        entry.actor = gate.value.principal_id;
        entry.subject = credential_id.empty() ? "unresolved" : credential_id;
        entry.detail = std::string("method=local_face;outcome=") +
            IdentityErrorToString(outcome);
        return audit_log_->Append(entry).Ok();
    };
    if (!revoked.Ok())
    {
        result.error = record_event(false, revoked.error)
            ? revoked.error : IdentityError::StorageFailure;
        return result;
    }

    const auto sessions = store_.ListSessions(gate.value.principal_id);
    if (!sessions.Ok())
    {
        static_cast<void>(record_event(false, sessions.error));
        result.error = IdentityError::StorageFailure;
        return result;
    }
    for (auto session : sessions.value)
    {
        if (session.auth_method != CredentialType::OwnerFaceVerification ||
            session.auth_credential_id != credential_id ||
            session.status != SessionStatus::Active)
            continue;
        session.status = SessionStatus::Revoked;
        const auto updated = store_.UpdateSession(session);
        if (!updated.Ok())
        {
            static_cast<void>(record_event(false, updated.error));
            result.error = IdentityError::StorageFailure;
            return result;
        }
    }
    if (!record_event(true, IdentityError::Ok))
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    return result;
}

Result<OwnerTrustedDeviceChallenge>
IdentityService::BeginOwnerTrustedDeviceVerificationChallenge(
    const std::string& credential_id)
{
    Result<OwnerTrustedDeviceChallenge> result;
    auto* provider = dynamic_cast<OwnerTrustedDeviceVerificationProvider*>(
        trusted_device_verification_provider_);
    if (provider == nullptr || provider->Method() != OwnerVerificationMethod::TrustedDevice)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    const auto owner = store_.FindOwner();
    if (!owner.Ok())
    {
        result.error = owner.error;
        return result;
    }
    if (!owner.value.has_value())
    {
        result.error = IdentityError::NotBootstrapped;
        return result;
    }
    if (owner.value->status != PrincipalStatus::Active)
    {
        result.error = owner.value->status == PrincipalStatus::Suspended
            ? IdentityError::PrincipalSuspended : IdentityError::PrincipalRevoked;
        return result;
    }
    const auto roles = store_.GetRoles(owner.value->id);
    if (!roles.Ok())
    {
        result.error = roles.error;
        return result;
    }
    if (std::find(roles.value.begin(), roles.value.end(), kRoleOwner) == roles.value.end())
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    return provider->BeginVerificationChallenge(
        credential_id, owner.value->id, NowUnixSeconds());
}

Result<OwnerTrustedDeviceChallenge>
IdentityService::BeginOwnerTrustedDeviceEnrollmentChallenge(
    const SessionId& owner_session,
    const std::string& credential_id,
    std::span<const std::uint8_t> device_public_key)
{
    Result<OwnerTrustedDeviceChallenge> result;
    const auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    auto* provider = dynamic_cast<OwnerTrustedDeviceVerificationProvider*>(
        trusted_device_verification_provider_);
    if (provider == nullptr || provider->Method() != OwnerVerificationMethod::TrustedDevice)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    return provider->BeginEnrollmentChallenge(
        credential_id, gate.value.principal_id, device_public_key, NowUnixSeconds());
}

Result<void> IdentityService::EnrollOwnerTrustedDevice(
    const SessionId& owner_session,
    const OwnerVerificationRequest& request)
{
    Result<void> result;
    const auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    auto* provider = dynamic_cast<OwnerTrustedDeviceVerificationProvider*>(
        trusted_device_verification_provider_);
    if (provider == nullptr || provider->Method() != OwnerVerificationMethod::TrustedDevice)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    if (audit_log_ == nullptr)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }

    const auto enrolled = provider->Enroll(request, NowUnixSeconds());
    const auto record_event = [&](bool succeeded, IdentityError outcome) {
        audit::AuditEntry entry;
        entry.category = "identity";
        entry.action = succeeded
            ? "owner_trusted_device_enrollment_succeeded"
            : "owner_trusted_device_enrollment_failed";
        entry.actor = gate.value.principal_id;
        entry.subject = request.credential_id.empty() ? "unresolved" : request.credential_id;
        entry.detail = std::string("method=trusted_device;outcome=") +
            IdentityErrorToString(outcome);
        return audit_log_->Append(entry).Ok();
    };
    if (!enrolled.Ok())
    {
        result.error = record_event(false, enrolled.error)
            ? enrolled.error : IdentityError::StorageFailure;
        return result;
    }
    if (!record_event(true, IdentityError::Ok))
    {
        static_cast<void>(provider->RevokeCredential(request.credential_id));
        result.error = IdentityError::StorageFailure;
        return result;
    }
    return result;
}

Result<void> IdentityService::RevokeOwnerTrustedDeviceCredential(
    const SessionId& owner_session,
    const std::string& credential_id)
{
    Result<void> result;
    const auto gate = RequireActiveOwnerSession(owner_session);
    if (!gate.Ok())
    {
        result.error = gate.error;
        return result;
    }
    auto* provider = dynamic_cast<OwnerTrustedDeviceVerificationProvider*>(
        trusted_device_verification_provider_);
    if (provider == nullptr || provider->Method() != OwnerVerificationMethod::TrustedDevice)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    if (audit_log_ == nullptr)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }

    const auto revoked = provider->RevokeCredential(credential_id);
    if (!revoked.Ok())
    {
        audit::AuditEntry failed;
        failed.category = "identity";
        failed.action = "owner_trusted_device_credential_revoke_failed";
        failed.actor = gate.value.principal_id;
        failed.subject = credential_id.empty() ? "unresolved" : credential_id;
        failed.detail = std::string("method=trusted_device;outcome=") +
            IdentityErrorToString(revoked.error);
        result.error = audit_log_->Append(failed).Ok()
            ? revoked.error : IdentityError::StorageFailure;
        return result;
    }

    // Provider deletion makes ValidateSession fail closed immediately, even if
    // the following session-row updates encounter a storage fault.
    const auto sessions = store_.ListSessions(gate.value.principal_id);
    if (!sessions.Ok())
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    for (auto session : sessions.value)
    {
        if (session.auth_method != CredentialType::TrustedDeviceVerification ||
            session.auth_credential_id != credential_id ||
            session.status != SessionStatus::Active)
            continue;
        session.status = SessionStatus::Revoked;
        if (!store_.UpdateSession(session).Ok())
        {
            result.error = IdentityError::StorageFailure;
            return result;
        }
    }

    audit::AuditEntry entry;
    entry.category = "identity";
    entry.action = "owner_trusted_device_credential_revoked";
    entry.actor = gate.value.principal_id;
    entry.subject = credential_id;
    entry.detail = "method=trusted_device;outcome=ok";
    if (!audit_log_->Append(entry).Ok())
        result.error = IdentityError::StorageFailure;
    return result;
}

Result<Session> IdentityService::ValidateSession(const SessionId& session_id) const
{
    Result<Session> result;
    auto session = store_.GetSession(session_id);
    if (!session.Ok())
    {
        result.error = session.error;
        return result;
    }
    if (session.value.status == SessionStatus::Revoked)
    {
        result.error = IdentityError::SessionRevoked;
        return result;
    }
    const auto now = NowUnixSeconds();
    if (session.value.expires_unix_seconds <= now ||
        session.value.status == SessionStatus::Expired ||
        (session.value.verification_expires_unix_seconds != 0 &&
         session.value.verification_expires_unix_seconds <= now))
    {
        result.error = IdentityError::SessionExpired;
        return result;
    }

    OwnerVerificationProvider* provider = nullptr;
    OwnerVerificationMethod method = OwnerVerificationMethod::LocalFace;
    if (session.value.auth_method == CredentialType::OwnerFaceVerification)
    {
        provider = face_verification_provider_;
        method = OwnerVerificationMethod::LocalFace;
    }
    else if (session.value.auth_method == CredentialType::TrustedDeviceVerification)
    {
        provider = trusted_device_verification_provider_;
        method = OwnerVerificationMethod::TrustedDevice;
    }
    if (session.value.auth_method == CredentialType::OwnerFaceVerification ||
        session.value.auth_method == CredentialType::TrustedDeviceVerification)
    {
        if (provider == nullptr || provider->Method() != method ||
            session.value.auth_credential_id.empty() ||
            session.value.auth_assurance_version.empty() ||
            session.value.auth_event_id.empty() ||
            !provider->IsCredentialActive(session.value.auth_credential_id) ||
            !provider->IsCredentialBoundToPrincipal(
                session.value.auth_credential_id, session.value.principal_id))
        {
            result.error = IdentityError::SessionRevoked;
            return result;
        }
    }
    result.value = session.value;
    return result;
}

Result<Session> IdentityService::RefreshSession(const SessionId& session_id)
{
    auto session = ValidateSession(session_id);
    if (!session.Ok())
    {
        return session;
    }
    const auto now = NowUnixSeconds();
    session.value.last_activity_unix_seconds = now;
    session.value.expires_unix_seconds = now + config_.session_lifetime_seconds;
    if (session.value.verification_expires_unix_seconds != 0)
    {
        session.value.expires_unix_seconds = std::min(
            session.value.expires_unix_seconds,
            session.value.verification_expires_unix_seconds);
    }
    auto updated = store_.UpdateSession(session.value);
    if (!updated.Ok())
    {
        Result<Session> result;
        result.error = updated.error;
        return result;
    }
    return session;
}

Result<void> IdentityService::RevokeSession(const SessionId& session_id)
{
    Result<void> result;
    auto session = store_.GetSession(session_id);
    if (!session.Ok())
    {
        result.error = session.error;
        return result;
    }
    session.value.status = SessionStatus::Revoked;
    return store_.UpdateSession(session.value);
}

Result<std::vector<Session>> IdentityService::ListSessions(
    const PrincipalId& id) const
{
    return store_.ListSessions(id);
}


Result<void> IdentityService::ChangeCredential(
    const SessionId& session_id,
    const std::string& current_secret,
    const std::string& new_secret)
{
    Result<void> result;
    auto session = ValidateSession(session_id);
    if (!session.Ok())
    {
        result.error = session.error;
        return result;
    }
    if (new_secret.empty())
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    auto principal = store_.GetPrincipal(session.value.principal_id);
    if (!principal.Ok())
    {
        result.error = principal.error;
        return result;
    }
    auto verifier = store_.GetCredentialVerifier(
        principal.value.id, CredentialType::LocalSecret);
    if (!verifier.Ok() || !VerifySecret(verifier.value, current_secret))
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }
    auto replacement_verifier = HashSecret(new_secret, secure_random_bytes_provider_);
    if (!replacement_verifier.Ok())
    {
        result.error = replacement_verifier.error;
        return result;
    }
    auto set = store_.SetCredentialVerifier(
        principal.value.id,
        CredentialType::LocalSecret,
        std::move(replacement_verifier.value));
    if (!set.Ok())
    {
        result.error = set.error;
        return result;
    }
    return store_.RevokeAllSessions(principal.value.id);
}


Result<IdentityService::MfaStatus> IdentityService::GetMfaStatus(
    const PrincipalId& id) const
{
    Result<MfaStatus> result;
    auto v = store_.GetCredentialVerifier(id, CredentialType::TotpSecret);
    result.value.totp_enrolled =
        v.Ok() && !v.value.empty() && v.value.rfind("pending:", 0) != 0;
    result.value.step_up_required_for_execute = result.value.totp_enrolled;
    return result;
}

Result<std::string> IdentityService::BeginTotpEnrollment(const SessionId& session)
{
    Result<std::string> result;
    auto s = ValidateSession(session);
    if (!s.Ok())
    {
        result.error = s.error;
        return result;
    }
    auto secret = totp::RandomSecret(20, totp_random_bytes_provider_);
    if (!secret.Ok())
    {
        result.error = secret.error;
        return result;
    }
    auto b32 = totp::Base32Encode(secret.value);
    // Stage pending secret as TotpSecret only after confirm — store under Local path:
    // use a reserved verifier key via TotpSecret with "pending:" prefix
    auto set = store_.SetCredentialVerifier(
        s.value.principal_id, CredentialType::TotpSecret, std::string("pending:") + b32);
    if (!set.Ok())
    {
        result.error = set.error;
        return result;
    }
    auto p = store_.GetPrincipal(s.value.principal_id);
    std::string name = p.Ok() ? p.value.display_name : "user";
    result.value = totp::ProvisioningUri(b32, name);
    return result;
}

Result<void> IdentityService::ConfirmTotpEnrollment(
    const SessionId& session, const std::string& code)
{
    Result<void> result;
    auto s = ValidateSession(session);
    if (!s.Ok())
    {
        result.error = s.error;
        return result;
    }
    auto v = store_.GetCredentialVerifier(s.value.principal_id, CredentialType::TotpSecret);
    if (!v.Ok() || v.value.rfind("pending:", 0) != 0)
    {
        result.error = IdentityError::MfaNotEnrolled;
        return result;
    }
    const std::string b32 = v.value.substr(8);
    const auto now = static_cast<std::int64_t>(NowUnixSeconds());
    if (!totp::VerifyCode(b32, code, now))
    {
        result.error = IdentityError::MfaInvalid;
        return result;
    }
    auto set = store_.SetCredentialVerifier(
        s.value.principal_id, CredentialType::TotpSecret, b32);
    if (!set.Ok())
    {
        result.error = set.error;
        return result;
    }
    return result;
}

Result<Session> IdentityService::AuthenticateWithMfa(
    const std::string& display_name,
    const std::string& secret,
    const std::string& totp_code)
{
    // Bypass login MFA gate so password can succeed; TOTP checked below.
    const bool prev = config_.require_mfa_on_login;
    config_.require_mfa_on_login = false;
    auto base = Authenticate(display_name, secret);
    config_.require_mfa_on_login = prev;
    if (!base.Ok())
        return base;
    auto st = GetMfaStatus(base.value.principal_id);
    if (!st.Ok() || !st.value.totp_enrolled)
        return base;
    auto v = store_.GetCredentialVerifier(
        base.value.principal_id, CredentialType::TotpSecret);
    if (!v.Ok() || v.value.empty() || v.value.rfind("pending:", 0) == 0)
        return base;
    const auto now = static_cast<std::int64_t>(NowUnixSeconds());
    if (!totp::VerifyCode(v.value, totp_code, now))
    {
        Result<Session> fail;
        fail.error = IdentityError::MfaInvalid;
        static_cast<void>(RevokeSession(base.value.id));
        return fail;
    }
    return base;
}


Result<std::vector<std::string>> IdentityService::GenerateRecoveryCodes(
    const SessionId& session)
{
    Result<std::vector<std::string>> result;
    auto s = ValidateSession(session);
    if (!s.Ok())
    {
        result.error = s.error;
        return result;
    }
    std::vector<std::string> plain;
    // Newline-separated Argon2 verifiers (hashes contain commas; never split on ',')
    std::string store_blob;
    for (int i = 0; i < 8; ++i)
    {
        auto raw = totp::RandomSecret(5, totp_random_bytes_provider_);
        if (!raw.Ok())
        {
            result.error = raw.error;
            return result;
        }
        std::string code = totp::Base32Encode(raw.value).substr(0, 10);
        plain.push_back(code);
        auto hashed = HashSecret(code, secure_random_bytes_provider_);
        if (!hashed.Ok())
        {
            result.error = hashed.error;
            return result;
        }
        if (!store_blob.empty())
            store_blob.push_back('\n');
        store_blob += hashed.value;
    }
    auto set = store_.SetCredentialVerifier(
        s.value.principal_id, CredentialType::RecoveryCodes, store_blob);
    if (!set.Ok())
    {
        result.error = set.error;
        return result;
    }
    result.value = std::move(plain);
    return result;
}

Result<void> IdentityService::ConsumeRecoveryCode(
    const PrincipalId& id, const std::string& code)
{
    Result<void> result;
    auto v = store_.GetCredentialVerifier(id, CredentialType::RecoveryCodes);
    if (!v.Ok() || v.value.empty())
    {
        result.error = IdentityError::MfaNotEnrolled;
        return result;
    }
    // Argon2 salts differ per hash — must VerifySecret, not re-hash and compare.
    std::string rest;
    bool found = false;
    std::size_t start = 0;
    while (start <= v.value.size())
    {
        auto nl = v.value.find('\n', start);
        std::string part = v.value.substr(
            start, nl == std::string::npos ? std::string::npos : nl - start);
        if (!part.empty())
        {
            if (!found && VerifySecret(part, code))
                found = true;
            else
            {
                if (!rest.empty())
                    rest.push_back('\n');
                rest += part;
            }
        }
        if (nl == std::string::npos)
            break;
        start = nl + 1;
    }
    if (!found)
    {
        result.error = IdentityError::MfaInvalid;
        return result;
    }
    auto set = store_.SetCredentialVerifier(id, CredentialType::RecoveryCodes, rest);
    if (!set.Ok())
    {
        result.error = set.error;
        return result;
    }
    return result;
}

Result<void> IdentityService::VerifyStepUp(
    const SessionId& session, const std::string& totp_or_recovery)
{
    Result<void> result;
    auto s = ValidateSession(session);
    if (!s.Ok())
    {
        result.error = s.error;
        return result;
    }
    auto st = GetMfaStatus(s.value.principal_id);
    if (!st.Ok() || !st.value.step_up_required_for_execute)
        return result; // no step-up required
    auto v = store_.GetCredentialVerifier(s.value.principal_id, CredentialType::TotpSecret);
    if (v.Ok() && !v.value.empty() && v.value.rfind("pending:", 0) != 0)
    {
        const auto now = static_cast<std::int64_t>(NowUnixSeconds());
        if (totp::VerifyCode(v.value, totp_or_recovery, now))
            return result;
    }
    auto cons = ConsumeRecoveryCode(s.value.principal_id, totp_or_recovery);
    if (cons.Ok())
        return result;
    result.error = IdentityError::MfaInvalid;
    return result;
}

} // namespace sovereign::identity
