#include "owner_face_presence_policy.hpp"

#include <cassert>
#include <iostream>

using namespace sovereign::identity;
using namespace sovereign::presence;

namespace
{
Principal Owner()
{
    Principal owner;
    owner.id.bytes[0] = 0xA1;
    owner.kind = PrincipalKind::Owner;
    owner.status = PrincipalStatus::Active;
    return owner;
}

Session FaceSession(const Principal& owner)
{
    Session session;
    session.id.bytes[0] = 0xB2;
    session.principal_id = owner.id;
    session.status = SessionStatus::Active;
    session.expires_unix_seconds = 1100;
    session.auth_method = CredentialType::OwnerFaceVerification;
    session.auth_credential_id = "owner-face-primary";
    session.auth_assurance_version = "face-assurance-v1";
    session.auth_event_id = "face-event-01";
    session.verification_expires_unix_seconds = 1050;
    return session;
}
} // namespace

int main()
{
    const auto owner = Owner();
    const auto valid = FaceSession(owner);
    const auto accepted = EvaluateOwnerFacePresenceSession(valid, owner, 1000);
    assert(accepted.allowed);
    assert(accepted.reason == OwnerFacePresenceBlockReason::None);
    assert(accepted.expires_at_unix_seconds == 1050);

    auto blocked = valid;
    blocked.auth_method = CredentialType::LocalSecret;
    assert(EvaluateOwnerFacePresenceSession(blocked, owner, 1000).reason ==
           OwnerFacePresenceBlockReason::WrongMethod);

    blocked = valid;
    blocked.auth_method = CredentialType::TrustedDeviceVerification;
    assert(EvaluateOwnerFacePresenceSession(blocked, owner, 1000).reason ==
           OwnerFacePresenceBlockReason::WrongMethod);

    blocked = valid;
    blocked.principal_id.bytes[1] = 0x01;
    assert(EvaluateOwnerFacePresenceSession(blocked, owner, 1000).reason ==
           OwnerFacePresenceBlockReason::WrongPrincipal);

    blocked = valid;
    blocked.status = SessionStatus::Revoked;
    assert(EvaluateOwnerFacePresenceSession(blocked, owner, 1000).reason ==
           OwnerFacePresenceBlockReason::SessionInactive);

    blocked = valid;
    blocked.expires_unix_seconds = 1000;
    assert(EvaluateOwnerFacePresenceSession(blocked, owner, 1000).reason ==
           OwnerFacePresenceBlockReason::SessionInactive);

    blocked = valid;
    blocked.verification_expires_unix_seconds = 1000;
    assert(EvaluateOwnerFacePresenceSession(blocked, owner, 1000).reason ==
           OwnerFacePresenceBlockReason::VerificationExpired);

    blocked = valid;
    blocked.auth_credential_id.clear();
    assert(EvaluateOwnerFacePresenceSession(blocked, owner, 1000).reason ==
           OwnerFacePresenceBlockReason::MissingCredentialEvidence);

    blocked = valid;
    blocked.auth_assurance_version.clear();
    assert(EvaluateOwnerFacePresenceSession(blocked, owner, 1000).reason ==
           OwnerFacePresenceBlockReason::MissingCredentialEvidence);

    blocked = valid;
    blocked.auth_event_id.clear();
    assert(EvaluateOwnerFacePresenceSession(blocked, owner, 1000).reason ==
           OwnerFacePresenceBlockReason::MissingCredentialEvidence);

    auto inactive_owner = owner;
    inactive_owner.status = PrincipalStatus::Suspended;
    assert(EvaluateOwnerFacePresenceSession(valid, inactive_owner, 1000).reason ==
           OwnerFacePresenceBlockReason::WrongPrincipal);

    assert(EvaluateOwnerFacePresenceSession(valid, owner, 0).reason ==
           OwnerFacePresenceBlockReason::InvalidContext);

    std::cout << "owner_face_presence_policy_smoke_test: PASS "
                 "(face-method-only, canonical active Owner, session/verification expiry, "
                 "revocation, and credential evidence fail-closed)\n";
    return 0;
}
