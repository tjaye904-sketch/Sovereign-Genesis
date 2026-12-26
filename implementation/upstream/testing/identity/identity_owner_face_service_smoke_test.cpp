#include "identity_service.hpp"
#include "identity_store_memory.hpp"
#include "audit_log.hpp"
#include "test_require.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace sovereign::identity;

namespace
{
std::uint64_t Now()
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

class FakeFaceLifecycleProvider final : public OwnerFaceVerificationProvider
{
public:
    OwnerVerificationMethod Method() const noexcept override
    {
        return OwnerVerificationMethod::LocalFace;
    }

    Result<OwnerFaceChallenge> BeginChallenge(
        OwnerFaceChallengePurpose purpose,
        const std::string& credential_id,
        std::uint64_t now) override
    {
        Result<OwnerFaceChallenge> result;
        if (credential_id.empty())
        {
            result.error = IdentityError::InvalidArgument;
            return result;
        }
        if (purpose == OwnerFaceChallengePurpose::Verification &&
            !active_.contains(credential_id))
        {
            result.error = IdentityError::NotFound;
            return result;
        }
        if (purpose == OwnerFaceChallengePurpose::Enrollment &&
            active_.contains(credential_id))
        {
            result.error = IdentityError::AlreadyExists;
            return result;
        }
        auto& challenge = result.value;
        challenge.challenge_id = "face-challenge-" + std::to_string(++next_id_);
        challenge.credential_id = credential_id;
        challenge.purpose = purpose;
        challenge.expires_at_unix_seconds = now + 45;
        challenge.actions = {
            OwnerFaceAction::TurnScreenLeft,
            OwnerFaceAction::TiltUp,
            OwnerFaceAction::TurnScreenRight,
            OwnerFaceAction::TiltDown,
            OwnerFaceAction::TurnScreenLeft,
            OwnerFaceAction::TiltUp};
        pending_[challenge.challenge_id] = purpose;
        return result;
    }

    Result<OwnerVerificationEvidence> Verify(
        const OwnerVerificationRequest& request) override
    {
        Result<OwnerVerificationEvidence> result;
        const auto pending = pending_.find(request.challenge_id);
        if (request.proof.empty() || pending == pending_.end() ||
            pending->second != OwnerFaceChallengePurpose::Verification ||
            !active_.contains(request.credential_id))
        {
            result.error = IdentityError::InvalidCredential;
            return result;
        }
        pending_.erase(pending);
        const auto now = Now();
        result.value = {
            .method = OwnerVerificationMethod::LocalFace,
            .credential_id = request.credential_id,
            .verified_at_unix_seconds = now,
            .expires_at_unix_seconds = now + 60,
            .assurance_version = "face-lifecycle-test-v1",
            .event_id = request.challenge_id};
        return result;
    }

    bool IsCredentialActive(const std::string& credential_id) const override
    {
        return active_.contains(credential_id);
    }

    Result<void> Enroll(
        const OwnerVerificationRequest& request,
        std::uint64_t) override
    {
        Result<void> result;
        const auto pending = pending_.find(request.challenge_id);
        if (request.proof.empty() || pending == pending_.end() ||
            pending->second != OwnerFaceChallengePurpose::Enrollment ||
            active_.contains(request.credential_id))
        {
            result.error = IdentityError::InvalidCredential;
            return result;
        }
        pending_.erase(pending);
        active_.insert(request.credential_id);
        return result;
    }

    Result<void> RevokeCredential(const std::string& credential_id) override
    {
        Result<void> result;
        active_.erase(credential_id);
        for (auto it = pending_.begin(); it != pending_.end();)
        {
            if (it->first.starts_with("face-challenge-"))
                it = pending_.erase(it);
            else
                ++it;
        }
        return result;
    }

private:
    std::uint64_t next_id_{0};
    std::unordered_set<std::string> active_;
    std::unordered_map<std::string, OwnerFaceChallengePurpose> pending_;
};
}

int main()
{
    MemoryIdentityStore store;
    REQUIRE(store.Open({}) == IdentityError::Ok);
    auto config = DefaultIdentityConfig();
    config.session_lifetime_seconds = 3600;

    const auto audit_dir = std::filesystem::temp_directory_path() /
        "sovereign-owner-face-service-audit-test";
    std::error_code ec;
    std::filesystem::remove_all(audit_dir, ec);
    sovereign::audit::AuditLog audit;
    REQUIRE(audit.Open(audit_dir) == sovereign::audit::AuditError::Ok);

    FakeFaceLifecycleProvider face;
    IdentityService identity(store, config, nullptr, nullptr, &face, nullptr, &audit);
    auto owner = identity.BootstrapOwner("owner", "owner-secret");
    REQUIRE(owner.Ok());
    auto owner_session = identity.Authenticate("owner", "owner-secret");
    REQUIRE(owner_session.Ok());

    auto operator_id = identity.CreateOperator(owner_session.value.id, "operator", "operator-secret");
    REQUIRE(operator_id.Ok());
    auto operator_session = identity.Authenticate("operator", "operator-secret");
    REQUIRE(operator_session.Ok());

    constexpr const char* credential = "owner-face-primary";
    REQUIRE(identity.CheckOwnerFaceVerificationCredential(credential).error ==
        IdentityError::Unauthorized);
    REQUIRE(identity.BeginOwnerFaceEnrollmentChallenge(
        operator_session.value.id, credential).error == IdentityError::Unauthorized);

    auto enrollment = identity.BeginOwnerFaceEnrollmentChallenge(
        owner_session.value.id, credential);
    REQUIRE(enrollment.Ok());
    const std::vector<std::uint8_t> proof{1, 2, 3};
    OwnerVerificationRequest enrollment_request{
        credential, enrollment.value.challenge_id, proof};
    REQUIRE(identity.EnrollOwnerFace(owner_session.value.id, enrollment_request).Ok());
    REQUIRE(face.IsCredentialActive(credential));
    REQUIRE(identity.CheckOwnerFaceVerificationCredential(credential).Ok());
    REQUIRE(identity.CheckOwnerFaceVerificationCredential("missing-face-credential").error ==
        IdentityError::Unauthorized);

    auto verification = identity.BeginOwnerFaceVerificationChallenge(credential);
    REQUIRE(verification.Ok());
    OwnerVerificationRequest verification_request{
        credential, verification.value.challenge_id, proof};
    auto face_session = identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::LocalFace, verification_request);
    REQUIRE(face_session.Ok());
    REQUIRE(face_session.value.principal_id == owner.value);
    REQUIRE(face_session.value.auth_method == CredentialType::OwnerFaceVerification);
    REQUIRE(face_session.value.auth_credential_id == credential);
    REQUIRE(identity.ValidateSession(face_session.value.id).Ok());

    REQUIRE(identity.RevokeOwnerFaceCredential(
        operator_session.value.id, credential).error == IdentityError::Unauthorized);
    REQUIRE(identity.RevokeOwnerFaceCredential(owner_session.value.id, credential).Ok());
    REQUIRE(!face.IsCredentialActive(credential));
    REQUIRE(identity.CheckOwnerFaceVerificationCredential(credential).error ==
        IdentityError::Unauthorized);
    REQUIRE(identity.ValidateSession(face_session.value.id).error ==
        IdentityError::SessionRevoked);
    REQUIRE(identity.ValidateSession(owner_session.value.id).Ok());

    const auto events = audit.ListByCategory("identity", 20);
    REQUIRE(events.Ok());
    bool enrolled_event = false;
    bool verified_event = false;
    bool revoked_event = false;
    for (const auto& event : events.value)
    {
        enrolled_event |= event.action == "owner_face_enrollment_succeeded";
        verified_event |= event.action == "owner_verification_succeeded";
        revoked_event |= event.action == "owner_face_credential_revoked";
        REQUIRE(event.detail.find("1,2,3") == std::string::npos);
    }
    REQUIRE(enrolled_event && verified_event && revoked_event);

    // If the audit chain cannot record enrollment, Core revokes the new credential.
    const auto closed_dir = audit_dir.string() + "-closed";
    sovereign::audit::AuditLog closed_audit;
    REQUIRE(closed_audit.Open(closed_dir) == sovereign::audit::AuditError::Ok);
    closed_audit.Close();
    MemoryIdentityStore closed_store;
    REQUIRE(closed_store.Open({}) == IdentityError::Ok);
    FakeFaceLifecycleProvider closed_face;
    IdentityService closed_identity(
        closed_store, config, nullptr, nullptr, &closed_face, nullptr, &closed_audit);
    REQUIRE(closed_identity.BootstrapOwner("owner", "secret").Ok());
    auto closed_owner_session = closed_identity.Authenticate("owner", "secret");
    REQUIRE(closed_owner_session.Ok());
    auto closed_enrollment = closed_identity.BeginOwnerFaceEnrollmentChallenge(
        closed_owner_session.value.id, credential);
    REQUIRE(closed_enrollment.Ok());
    OwnerVerificationRequest closed_request{
        credential, closed_enrollment.value.challenge_id, proof};
    REQUIRE(closed_identity.EnrollOwnerFace(
        closed_owner_session.value.id, closed_request).error ==
        IdentityError::StorageFailure);
    REQUIRE(!closed_face.IsCredentialActive(credential));

    audit.Close();
    std::filesystem::remove_all(audit_dir, ec);
    std::filesystem::remove_all(closed_dir, ec);
    std::cout << "identity_owner_face_service_smoke_test: PASS (Owner-gated enrollment/revocation, independent verification, provenance, audit fail-closed, and method-scoped session revocation)\n";
    return 0;
}
