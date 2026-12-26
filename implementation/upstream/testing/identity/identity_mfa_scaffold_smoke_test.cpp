#include "identity_service.hpp"
#include "identity_store_memory.hpp"
#include "test_require.hpp"
#include <iostream>
using namespace sovereign::identity;
namespace
{
int FailRandomBytes(unsigned char*, int) { return 0; }
}
int main()
{
    MemoryIdentityStore store;
    REQUIRE(store.Open({}) == IdentityError::Ok);
    IdentityService identity(store, DefaultIdentityConfig());
    REQUIRE(identity.BootstrapOwner("owner", "secret").Ok());
    auto sess = identity.Authenticate("owner", "secret");
    REQUIRE(sess.Ok());
    auto st = identity.GetMfaStatus(sess.value.principal_id);
    REQUIRE(st.Ok());
    REQUIRE(st.value.totp_enrolled == false);
    auto again = identity.AuthenticateWithMfa("owner", "secret", "000000");
    REQUIRE(again.Ok()); // not enrolled → MFA optional
    auto begin = identity.BeginTotpEnrollment(sess.value.id);
    REQUIRE(begin.Ok());
    REQUIRE(begin.value.find("otpauth://totp/") == 0);
    // still not enrolled until confirm
    auto st2 = identity.GetMfaStatus(sess.value.principal_id);
    REQUIRE(st2.Ok());
    REQUIRE(st2.value.totp_enrolled == false);
    MemoryIdentityStore failing_store;
    REQUIRE(failing_store.Open({}) == IdentityError::Ok);
    IdentityService failing_identity(failing_store, DefaultIdentityConfig(), &FailRandomBytes);
    REQUIRE(failing_identity.BootstrapOwner("owner", "secret").Ok());
    auto failing_session = failing_identity.Authenticate("owner", "secret");
    REQUIRE(failing_session.Ok());
    auto failed_enrollment = failing_identity.BeginTotpEnrollment(failing_session.value.id);
    REQUIRE(!failed_enrollment.Ok());
    auto staged_secret = failing_store.GetCredentialVerifier(failing_session.value.principal_id, CredentialType::TotpSecret);
    REQUIRE(!staged_secret.Ok());
    auto failed_recovery = failing_identity.GenerateRecoveryCodes(failing_session.value.id);
    REQUIRE(!failed_recovery.Ok());
    auto recovery_material = failing_store.GetCredentialVerifier(failing_session.value.principal_id, CredentialType::RecoveryCodes);
    REQUIRE(!recovery_material.Ok());
    std::cout << "identity_mfa_scaffold_smoke_test: OK\n";
    return 0;
}
