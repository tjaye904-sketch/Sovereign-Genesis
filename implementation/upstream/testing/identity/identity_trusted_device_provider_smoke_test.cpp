#include "identity_service.hpp"
#include "identity_store_memory.hpp"
#include "owner_trusted_device_store.hpp"
#include "owner_trusted_device_verification_provider.hpp"
#include "audit_log.hpp"
#include "test_require.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include <sys/stat.h>

#include <openssl/evp.h>

using namespace sovereign::identity;

namespace
{
struct DeviceKeyPair
{
    std::array<std::uint8_t, 32> private_key{};
    std::array<std::uint8_t, 32> public_key{};
};

DeviceKeyPair MakeKeyPair()
{
    DeviceKeyPair pair;
    EVP_PKEY_CTX* context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    REQUIRE(context != nullptr);
    REQUIRE(EVP_PKEY_keygen_init(context) == 1);
    EVP_PKEY* key = nullptr;
    REQUIRE(EVP_PKEY_keygen(context, &key) == 1);
    EVP_PKEY_CTX_free(context);
    std::size_t private_size = pair.private_key.size();
    std::size_t public_size = pair.public_key.size();
    REQUIRE(EVP_PKEY_get_raw_private_key(
        key, pair.private_key.data(), &private_size) == 1);
    REQUIRE(EVP_PKEY_get_raw_public_key(
        key, pair.public_key.data(), &public_size) == 1);
    EVP_PKEY_free(key);
    REQUIRE(private_size == pair.private_key.size());
    REQUIRE(public_size == pair.public_key.size());
    return pair;
}

std::vector<std::uint8_t> Sign(
    const std::array<std::uint8_t, 32>& private_key,
    const std::string& payload)
{
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, private_key.data(), private_key.size());
    REQUIRE(key != nullptr);
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    REQUIRE(context != nullptr);
    REQUIRE(EVP_DigestSignInit(context, nullptr, nullptr, nullptr, key) == 1);
    std::vector<std::uint8_t> signature(64);
    std::size_t signature_size = signature.size();
    REQUIRE(EVP_DigestSign(context, signature.data(), &signature_size,
        reinterpret_cast<const unsigned char*>(payload.data()), payload.size()) == 1);
    EVP_MD_CTX_free(context);
    EVP_PKEY_free(key);
    REQUIRE(signature_size == 64);
    return signature;
}

std::uint64_t UnixNow()
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}
}

int main()
{
    const auto root = std::filesystem::temp_directory_path() /
        "sovereign-trusted-device-provider-smoke";
    const auto audit_root = root.string() + "-audit";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::remove_all(audit_root, ec);

    OwnerTrustedDeviceStore device_store(root / "registry");
    std::uint64_t provider_now = UnixNow();
    std::uint64_t monotonic_now_ms = 10000;
    LocalOwnerTrustedDeviceVerificationProvider device_provider(
        device_store, {}, nullptr,
        [&]() { return provider_now; },
        [&]() { return monotonic_now_ms; });
    REQUIRE(device_provider.Method() == OwnerVerificationMethod::TrustedDevice);
    REQUIRE(device_provider.Open() == IdentityError::Ok);

    MemoryIdentityStore identity_store;
    REQUIRE(identity_store.Open({}) == IdentityError::Ok);
    sovereign::audit::AuditLog audit_log;
    REQUIRE(audit_log.Open(audit_root) == sovereign::audit::AuditError::Ok);
    auto config = DefaultIdentityConfig();
    config.session_lifetime_seconds = 3600;
    IdentityService identity(identity_store, config, nullptr, nullptr,
        nullptr, &device_provider, &audit_log);

    const auto owner_id = identity.BootstrapOwner("owner", "owner-secret");
    REQUIRE(owner_id.Ok());
    const auto owner_session = identity.Authenticate("owner", "owner-secret");
    REQUIRE(owner_session.Ok());
    REQUIRE(owner_session.value.principal_id == owner_id.value);

    const auto device = MakeKeyPair();
    const std::string credential_id = "owner-phone-primary";

    // Pairing begins only from a live authenticated Owner session.
    SessionId absent_owner_session{};
    const auto denied_pairing = identity.BeginOwnerTrustedDeviceEnrollmentChallenge(
        absent_owner_session, credential_id, device.public_key);
    REQUIRE(denied_pairing.error == IdentityError::NotFound);

    const auto enrollment = identity.BeginOwnerTrustedDeviceEnrollmentChallenge(
        owner_session.value.id, credential_id, device.public_key);
    REQUIRE(enrollment.Ok());
    REQUIRE(enrollment.value.purpose == OwnerTrustedDeviceChallengePurpose::Enrollment);
    REQUIRE(enrollment.value.credential_id == credential_id);
    REQUIRE(enrollment.value.owner_principal_id_hex == sovereign::ToHex(owner_id.value.bytes));
    REQUIRE(enrollment.value.public_key_fingerprint.size() == 64);
    REQUIRE(enrollment.value.nonce_hex.size() == 64);
    REQUIRE(enrollment.value.signing_payload.find(
        "sovereign-owner-trusted-device-v1\nenrollment\n") == 0);
    REQUIRE(enrollment.value.expires_at_unix_seconds >
        enrollment.value.issued_at_unix_seconds);
    REQUIRE(!device_provider.IsCredentialActive(credential_id));

    const auto enrollment_signature =
        Sign(device.private_key, enrollment.value.signing_payload);
    OwnerVerificationRequest enrollment_request{
        .credential_id = credential_id,
        .challenge_id = enrollment.value.challenge_id,
        .proof = enrollment_signature};
    REQUIRE(identity.EnrollOwnerTrustedDevice(
        owner_session.value.id, enrollment_request).Ok());
    REQUIRE(device_provider.IsCredentialActive(credential_id));
    REQUIRE(device_provider.IsCredentialBoundToPrincipal(credential_id, owner_id.value));

    const auto persisted = device_store.Load(credential_id);
    REQUIRE(persisted.Ok());
    REQUIRE(persisted.value.owner_principal_id == owner_id.value);
    REQUIRE(persisted.value.public_key == device.public_key);
    REQUIRE(persisted.value.created_unix_seconds > 0);

    // The on-disk registry contains the public key, never the device private key.
    std::size_t registry_records = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root / "registry"))
    {
        REQUIRE(entry.is_regular_file());
        REQUIRE(entry.path().extension() == ".otd");
        struct stat file_status {};
        REQUIRE(::stat(entry.path().c_str(), &file_status) == 0);
        REQUIRE((file_status.st_mode & 0777) == 0600);
        std::ifstream input(entry.path(), std::ios::binary);
        REQUIRE(input.good());
        const std::vector<std::uint8_t> bytes{
            std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>{}};
        REQUIRE(std::search(bytes.begin(), bytes.end(),
            device.private_key.begin(), device.private_key.end()) == bytes.end());
        ++registry_records;
    }
    struct stat registry_status {};
    REQUIRE(::stat((root / "registry").c_str(), &registry_status) == 0);
    REQUIRE((registry_status.st_mode & 0777) == 0700);
    REQUIRE(registry_records == 1);

    // A public key cannot be paired under a second credential identifier.
    const auto duplicate_key = identity.BeginOwnerTrustedDeviceEnrollmentChallenge(
        owner_session.value.id, "owner-phone-alias", device.public_key);
    REQUIRE(duplicate_key.error == IdentityError::AlreadyExists);

    // An unrelated Owner principal cannot take over this credential binding.
    PrincipalId unrelated_owner{};
    unrelated_owner.bytes[0] = 0x7f;
    const auto wrong_owner_challenge =
        device_provider.BeginVerificationChallenge(
            credential_id, unrelated_owner, UnixNow());
    REQUIRE(wrong_owner_challenge.error == IdentityError::Unauthorized);

    // Fresh verification challenges are independent of the enrollment proof.
    provider_now = UnixNow();
    const auto verification =
        identity.BeginOwnerTrustedDeviceVerificationChallenge(credential_id);
    REQUIRE(verification.Ok());
    REQUIRE(verification.value.purpose == OwnerTrustedDeviceChallengePurpose::Verification);
    REQUIRE(verification.value.challenge_id != enrollment.value.challenge_id);
    REQUIRE(verification.value.nonce_hex != enrollment.value.nonce_hex);
    REQUIRE(verification.value.signing_payload.find(
        "sovereign-owner-trusted-device-v1\nverification\n") == 0);

    const auto verification_signature =
        Sign(device.private_key, verification.value.signing_payload);
    OwnerVerificationRequest verification_request{
        .credential_id = credential_id,
        .challenge_id = verification.value.challenge_id,
        .proof = verification_signature};
    const auto device_session = identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::TrustedDevice, verification_request);
    REQUIRE(device_session.Ok());
    REQUIRE(device_session.value.principal_id == owner_id.value);
    REQUIRE(device_session.value.auth_method == CredentialType::TrustedDeviceVerification);
    REQUIRE(device_session.value.origin_label == "owner-trusted-device");
    REQUIRE(device_session.value.auth_credential_id == credential_id);
    REQUIRE(device_session.value.auth_assurance_version == "ed25519-device-possession-v1");
    REQUIRE(device_session.value.auth_event_id == verification.value.challenge_id);
    REQUIRE(device_session.value.expires_unix_seconds <=
        device_session.value.verification_expires_unix_seconds);
    REQUIRE(identity.ValidateSession(device_session.value.id).Ok());

    // A valid signature is one-shot: replaying the same request cannot issue
    // another Owner session.
    const auto replay = identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::TrustedDevice, verification_request);
    REQUIRE(replay.error == IdentityError::InvalidCredential);

    // A different device cannot sign the current device's challenge.
    const auto other_device = MakeKeyPair();
    const auto other_device_challenge =
        identity.BeginOwnerTrustedDeviceVerificationChallenge(credential_id);
    REQUIRE(other_device_challenge.Ok());
    const auto wrong_device_signature =
        Sign(other_device.private_key, other_device_challenge.value.signing_payload);
    OwnerVerificationRequest wrong_signature{
        .credential_id = credential_id,
        .challenge_id = other_device_challenge.value.challenge_id,
        .proof = wrong_device_signature};
    REQUIRE(identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::TrustedDevice, wrong_signature).error ==
        IdentityError::InvalidCredential);
    const auto right_device_signature =
        Sign(device.private_key, other_device_challenge.value.signing_payload);
    OwnerVerificationRequest after_failed_proof{
        .credential_id = credential_id,
        .challenge_id = other_device_challenge.value.challenge_id,
        .proof = right_device_signature};
    REQUIRE(identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::TrustedDevice, after_failed_proof).error ==
        IdentityError::InvalidCredential);

    // Challenge expiry consumes the challenge and rejects even a valid signature.
    provider_now = UnixNow();
    const auto expiring = identity.BeginOwnerTrustedDeviceVerificationChallenge(credential_id);
    REQUIRE(expiring.Ok());
    const auto expired_signature =
        Sign(device.private_key, expiring.value.signing_payload);
    OwnerVerificationRequest expired_request{
        .credential_id = credential_id,
        .challenge_id = expiring.value.challenge_id,
        .proof = expired_signature};
    provider_now = expiring.value.expires_at_unix_seconds + 1;
    REQUIRE(identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::TrustedDevice, expired_request).error ==
        IdentityError::InvalidCredential);
    provider_now = UnixNow();

    // Monotonic expiry remains effective even if the wall clock moves backward.
    const auto monotonic_expiring =
        identity.BeginOwnerTrustedDeviceVerificationChallenge(credential_id);
    REQUIRE(monotonic_expiring.Ok());
    const auto monotonic_signature =
        Sign(device.private_key, monotonic_expiring.value.signing_payload);
    OwnerVerificationRequest monotonic_expired_request{
        .credential_id = credential_id,
        .challenge_id = monotonic_expiring.value.challenge_id,
        .proof = monotonic_signature};
    provider_now = 1; // Simulate a wall-clock rollback.
    monotonic_now_ms += 60001;
    REQUIRE(identity.AuthenticateOwnerWithMethod(
        OwnerVerificationMethod::TrustedDevice, monotonic_expired_request).error ==
        IdentityError::InvalidCredential);
    provider_now = UnixNow();
    monotonic_now_ms += 1;

    // A second process can reopen the durable registry and verify the stored
    // public key / owner binding without ever acquiring the private key.
    OwnerTrustedDeviceStore reopened_store(root / "registry");
    REQUIRE(reopened_store.Open() == IdentityError::Ok);
    const auto reopened_record = reopened_store.Load(credential_id);
    REQUIRE(reopened_record.Ok());
    REQUIRE(reopened_record.value.owner_principal_id == owner_id.value);
    REQUIRE(reopened_record.value.public_key == device.public_key);
    LocalOwnerTrustedDeviceVerificationProvider reopened_provider(
        reopened_store, {}, nullptr, [&]() { return provider_now; });
    REQUIRE(reopened_provider.Method() == OwnerVerificationMethod::TrustedDevice);

    // Revocation invalidates this method's existing Owner session.
    REQUIRE(identity.RevokeOwnerTrustedDeviceCredential(
        owner_session.value.id, credential_id).Ok());
    REQUIRE(!device_provider.IsCredentialActive(credential_id));
    REQUIRE(identity.ValidateSession(device_session.value.id).error ==
        IdentityError::SessionRevoked);
    REQUIRE(identity.BeginOwnerTrustedDeviceVerificationChallenge(credential_id).error ==
        IdentityError::NotFound);

    // Revocation is independently auditable without exposing signatures or keys.
    const auto events = audit_log.ListByCategory("identity", 100);
    REQUIRE(events.Ok());
    bool saw_enrollment = false;
    bool saw_revocation = false;
    bool saw_successful_verification = false;
    for (const auto& event : events.value)
    {
        saw_enrollment = saw_enrollment ||
            event.action == "owner_trusted_device_enrollment_succeeded";
        saw_revocation = saw_revocation ||
            event.action == "owner_trusted_device_credential_revoked";
        saw_successful_verification = saw_successful_verification ||
            event.action == "owner_verification_succeeded";
        REQUIRE(event.detail.find("private_key") == std::string::npos);
        REQUIRE(event.detail.find("signature") == std::string::npos);
        REQUIRE(event.detail.find("nonce") == std::string::npos);
    }
    REQUIRE(saw_enrollment && saw_revocation && saw_successful_verification);

    audit_log.Close();
    identity_store.Close();
    std::filesystem::remove_all(root, ec);
    std::filesystem::remove_all(audit_root, ec);
    std::cout << "identity_trusted_device_provider_smoke_test: OK\n";
    return 0;
}
