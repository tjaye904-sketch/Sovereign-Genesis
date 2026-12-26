#include "owner_face_presence_policy.hpp"

#include <algorithm>

namespace sovereign::presence
{

OwnerFacePresenceDecision EvaluateOwnerFacePresenceSession(
    const sovereign::identity::Session& session,
    const sovereign::identity::Principal& owner,
    std::uint64_t now_unix_seconds) noexcept
{
    using sovereign::identity::CredentialType;
    using sovereign::identity::PrincipalKind;
    using sovereign::identity::PrincipalStatus;
    using sovereign::identity::SessionStatus;

    if (now_unix_seconds == 0)
        return {false, OwnerFacePresenceBlockReason::InvalidContext, 0};

    if (owner.kind != PrincipalKind::Owner ||
        owner.status != PrincipalStatus::Active ||
        session.principal_id != owner.id)
        return {false, OwnerFacePresenceBlockReason::WrongPrincipal, 0};

    if (session.status != SessionStatus::Active ||
        session.expires_unix_seconds <= now_unix_seconds)
        return {false, OwnerFacePresenceBlockReason::SessionInactive, 0};

    if (session.auth_method != CredentialType::OwnerFaceVerification)
        return {false, OwnerFacePresenceBlockReason::WrongMethod, 0};

    if (session.auth_credential_id.empty() ||
        session.auth_assurance_version.empty() ||
        session.auth_event_id.empty() ||
        session.verification_expires_unix_seconds == 0)
        return {false, OwnerFacePresenceBlockReason::MissingCredentialEvidence, 0};

    if (session.verification_expires_unix_seconds <= now_unix_seconds)
        return {false, OwnerFacePresenceBlockReason::VerificationExpired, 0};

    return {
        true,
        OwnerFacePresenceBlockReason::None,
        std::min(session.expires_unix_seconds,
                 session.verification_expires_unix_seconds)};
}

} // namespace sovereign::presence
