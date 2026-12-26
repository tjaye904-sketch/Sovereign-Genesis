#include "identity_service.hpp"
#include "audit_log.hpp"
#include "identity_store_file.hpp"
#include "identity_store_memory.hpp"
#include "test_require.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using namespace sovereign::identity;

class FakeOwnerVerificationProvider final : public OwnerVerificationProvider
{
public:
    explicit FakeOwnerVerificationProvider(OwnerVerificationMethod method)
        : method_(method)
    {
    }

    OwnerVerificationMethod Method() const noexcept override { return method_; }

    Result<OwnerVerificationEvidence> Verify(
        const OwnerVerificationRequest& request) override
    {
        Result<OwnerVerificationEvidence> result;
        if (request.credential_id.empty() || request.proof.empty() ||
            (method_ == OwnerVerificationMethod::TrustedDevice &&
             request.challenge_id.empty()))
        {
            result.error = IdentityError::InvalidCredential;
            return result;
        }
        const auto now = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        result.value = {
            .method = method_,
            .credential_id = request.credential_id,
            .verified_at_unix_seconds = now,
            .expires_at_unix_seconds = now + 60,
            .assurance_version = method_ == OwnerVerificationMethod::LocalFace
                ? "face-test-v1" : "device-test-v1",
            .event_id = method_ == OwnerVerificationMethod::LocalFace
                ? "face-event-1" : "device-event-1"};
        return result;
    }

    bool IsCredentialActive(const std::string& credential_id) const override
    {
        return active_ && !credential_id.empty();
    }

    void Revoke() { active_ = false; }

private:
    OwnerVerificationMethod method_;
    bool active_{true};
};

int main()
{
    MemoryIdentityStore store;
    REQUIRE(store.Open({}) == IdentityError::Ok);
    auto config = DefaultIdentityConfig();
    config.session_lifetime_seconds = 3600;

    FakeOwnerVerificationProvider face(OwnerVerificationMethod::LocalFace);
    FakeOwnerVerificationProvider device(OwnerVerificationMethod::TrustedDevice);
    const auto audit_dir = std::filesystem::temp_directory_path() /
        "sovereign-owner-verification-audit-test";
    std::error_code audit_ec;
    std::filesystem::remove_all(audit_dir, audit_ec);
    sovereign::audit::AuditLog audit_log;
    REQUIRE(audit_log.Open(audit_dir) == sovereign::audit::AuditError::Ok);
    IdentityService identity(store, config, nullptr, nullptr, &face, &device, &audit_log);
    auto owner = identity.BootstrapOwner("owner", "local-secret");
    REQUIRE(owner.Ok());

    const std::vector<std::uint8_t> proof{1, 2, 3, 4};
    OwnerVerificationRequest face_request{
        .credential_id = "owner-face-credential",
        .challenge_id = {},
        .proof = proof};
    OwnerVerificationRequest device_request{
        .credential_id = "owner-device-credential",
        .challenge_id = "challenge-123",
        .proof = proof};

    auto face_session = identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::LocalFace, face_request);
    REQUIRE(face_session.Ok());
    REQUIRE(face_session.value.principal_id == owner.value);
    REQUIRE(face_session.value.auth_method == CredentialType::OwnerFaceVerification);
    REQUIRE(face_session.value.origin_label == "owner-face");
    REQUIRE(face_session.value.auth_credential_id == face_request.credential_id);
    REQUIRE(face_session.value.auth_assurance_version == "face-test-v1");
    REQUIRE(face_session.value.auth_event_id == "face-event-1");
    REQUIRE(face_session.value.verification_expires_unix_seconds > 0);
    REQUIRE(identity.ValidateSession(face_session.value.id).Ok());

    auto device_session = identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::TrustedDevice, device_request);
    REQUIRE(device_session.Ok());
    REQUIRE(device_session.value.principal_id == face_session.value.principal_id);
    REQUIRE(device_session.value.auth_method == CredentialType::TrustedDeviceVerification);
    REQUIRE(device_session.value.origin_label == "owner-trusted-device");
    REQUIRE(identity.ValidateSession(device_session.value.id).Ok());

    // Unknown methods are denied and produce a non-secret audit event.
    auto unknown = identity.AuthenticateOwnerWithMethod(
        static_cast<OwnerVerificationMethod>(99), device_request);
    REQUIRE(unknown.error == IdentityError::InvalidArgument);
    auto verification_events = audit_log.ListByCategory("identity", 20);
    REQUIRE(verification_events.Ok() && verification_events.value.size() == 3);
    std::size_t successful_events = 0;
    std::size_t failed_events = 0;
    for (const auto& event : verification_events.value)
    {
        successful_events += event.action == "owner_verification_succeeded" ? 1U : 0U;
        failed_events += event.action == "owner_verification_failed" ? 1U : 0U;
        REQUIRE(event.detail.find("1,2,3,4") == std::string::npos);
        REQUIRE(event.detail.find("proof") == std::string::npos);
    }
    REQUIRE(successful_events == 2 && failed_events == 1);

    // Audit storage failure must not leave a usable Owner session behind.
    const auto closed_audit_dir = audit_dir.string() + "-closed";
    sovereign::audit::AuditLog closed_audit;
    REQUIRE(closed_audit.Open(closed_audit_dir) == sovereign::audit::AuditError::Ok);
    closed_audit.Close();
    FakeOwnerVerificationProvider audit_failure_face(OwnerVerificationMethod::LocalFace);
    IdentityService audit_failure_identity(
        store, config, nullptr, nullptr, &audit_failure_face, nullptr, &closed_audit);
    auto audit_failure = audit_failure_identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::LocalFace, face_request);
    REQUIRE(audit_failure.error == IdentityError::StorageFailure);
    auto owner_sessions = store.ListSessions(owner.value);
    REQUIRE(owner_sessions.Ok());
    bool found_revoked_unlogged_session = false;
    for (const auto& session : owner_sessions.value)
    {
        if (session.auth_event_id == "face-event-1" &&
            session.auth_method == CredentialType::OwnerFaceVerification &&
            session.status == SessionStatus::Revoked)
            found_revoked_unlogged_session = true;
    }
    REQUIRE(found_revoked_unlogged_session);
    std::filesystem::remove_all(closed_audit_dir, audit_ec);

    auto refreshed_device_session = identity.RefreshSession(device_session.value.id);
    REQUIRE(refreshed_device_session.Ok());
    REQUIRE(refreshed_device_session.value.expires_unix_seconds <=
            refreshed_device_session.value.verification_expires_unix_seconds);

    // Revoking one credential invalidates only sessions established by that method.
    face.Revoke();
    REQUIRE(identity.ValidateSession(face_session.value.id).error ==
            IdentityError::SessionRevoked);
    REQUIRE(identity.ValidateSession(device_session.value.id).Ok());

    // Each method works with the other provider entirely absent.
    FakeOwnerVerificationProvider active_face(OwnerVerificationMethod::LocalFace);
    IdentityService face_only(store, config, nullptr, nullptr, &active_face, nullptr);
    REQUIRE(face_only.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::LocalFace, face_request).Ok());
    REQUIRE(face_only.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::TrustedDevice, device_request).error ==
        IdentityError::InvalidArgument);
    device.Revoke();
    REQUIRE(identity.ValidateSession(device_session.value.id).error ==
            IdentityError::SessionRevoked);

    // Trusted-device path requires a challenge; unknown methods fail closed.
    OwnerVerificationRequest no_challenge{
        .credential_id = "device",
        .challenge_id = {},
        .proof = proof};
    FakeOwnerVerificationProvider active_device(OwnerVerificationMethod::TrustedDevice);
    IdentityService device_only(store, config, nullptr, nullptr, nullptr, &active_device);
    REQUIRE(device_only.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::TrustedDevice, no_challenge).error ==
        IdentityError::InvalidArgument);
    REQUIRE(device_only.AuthenticateOwnerWithMethod(
        static_cast<OwnerVerificationMethod>(99), device_request).error ==
        IdentityError::InvalidArgument);

    // Session provenance survives the file store and remains provider-revocable.
    const auto dir = std::filesystem::temp_directory_path() /
        "sovereign-owner-verification-session-test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    FakeOwnerVerificationProvider persistent_device(OwnerVerificationMethod::TrustedDevice);
    SessionId persisted_session{};
    {
        FileIdentityStore file_store;
        REQUIRE(file_store.Open(dir) == IdentityError::Ok);
        IdentityService file_identity(
            file_store, config, nullptr, nullptr, nullptr, &persistent_device);
        auto file_owner = file_identity.BootstrapOwner("owner", "secret");
        REQUIRE(file_owner.Ok());
        auto file_session = file_identity.AuthenticateOwnerWithMethod(
            OwnerVerificationMethod::TrustedDevice, device_request);
        REQUIRE(file_session.Ok());
        persisted_session = file_session.value.id;
        file_store.Close();
    }
    {
        FileIdentityStore reopened;
        REQUIRE(reopened.Open(dir) == IdentityError::Ok);
        IdentityService restarted(
            reopened, config, nullptr, nullptr, nullptr, &persistent_device);
        auto restored = restarted.ValidateSession(persisted_session);
        REQUIRE(restored.Ok());
        REQUIRE(restored.value.auth_method == CredentialType::TrustedDeviceVerification);
        REQUIRE(restored.value.auth_credential_id == device_request.credential_id);
        REQUIRE(restored.value.auth_event_id == "device-event-1");
        persistent_device.Revoke();
        REQUIRE(restarted.ValidateSession(persisted_session).error ==
                IdentityError::SessionRevoked);
        reopened.Close();
    }
    std::filesystem::remove_all(dir, ec);
    audit_log.Close();
    std::filesystem::remove_all(audit_dir, audit_ec);

    std::cout << "identity_owner_verification_smoke_test: OK\n";
    return 0;
}
