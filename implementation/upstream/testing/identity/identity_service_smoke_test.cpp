#include "identity_service.hpp"
#include "identity_store_memory.hpp"
#include "test_require.hpp"

#include <iostream>

using namespace sovereign::identity;

int main()
{
    REQUIRE(static_cast<int>(CredentialType::LocalSecret) !=
            static_cast<int>(CredentialType::TotpSecret));
    REQUIRE(static_cast<int>(CredentialType::TotpSecret) !=
            static_cast<int>(CredentialType::RecoveryCodes));
    REQUIRE(static_cast<int>(CredentialType::RecoveryCodes) !=
            static_cast<int>(CredentialType::LocalToken));
    REQUIRE(static_cast<int>(CredentialType::LocalToken) !=
            static_cast<int>(CredentialType::LocalSecret));

    MemoryIdentityStore store;
    REQUIRE(store.Open({}) == IdentityError::Ok);

    IdentityConfig config = DefaultIdentityConfig();
    config.session_lifetime_seconds = 3600;
    IdentityService identity(store, config);

    // Not bootstrapped yet
    auto early = identity.Authenticate("owner", "secret");
    REQUIRE(early.error == IdentityError::InvalidCredential);

    auto boot = identity.BootstrapOwner("owner", "secret");
    REQUIRE(boot.Ok());
    REQUIRE(!IsNil(boot.value));
    auto owner_for_recovery = identity.GetOwnerForRecovery();
    REQUIRE(owner_for_recovery.Ok());
    REQUIRE(owner_for_recovery.value.id == boot.value);
    REQUIRE(owner_for_recovery.value.display_name == "owner");

    auto boot2 = identity.BootstrapOwner("owner2", "x");
    REQUIRE(boot2.error == IdentityError::AlreadyBootstrapped);

    auto bad = identity.Authenticate("owner", "wrong");
    REQUIRE(bad.error == IdentityError::InvalidCredential);

    auto session = identity.Authenticate("owner", "secret");
    REQUIRE(session.Ok());
    REQUIRE(session.value.status == SessionStatus::Active);

    auto valid = identity.ValidateSession(session.value.id);
    REQUIRE(valid.Ok());

    auto op = identity.CreateOperator(
        session.value.id,
        "alice",
        "alice-secret");
    REQUIRE(op.Ok());

    auto op_session = identity.Authenticate("alice", "alice-secret");
    REQUIRE(op_session.Ok());

    // Operator cannot create operators
    auto denied = identity.CreateOperator(
        op_session.value.id,
        "bob",
        "x");
    REQUIRE(denied.error == IdentityError::Unauthorized);

    auto roles = identity.GetRoles(boot.value);
    REQUIRE(roles.Ok());
    REQUIRE(!roles.value.empty());

    REQUIRE(identity.RevokeSession(session.value.id).Ok());
    auto after = identity.ValidateSession(session.value.id);
    REQUIRE(after.error == IdentityError::SessionRevoked);

    auto owner_session_for_recovery = identity.Authenticate("owner", "secret");
    REQUIRE(owner_session_for_recovery.Ok());

    auto wrong_name_reset = identity.ResetOwnerCredentialForRecovery(
        "not-the-owner", "recovered-secret");
    REQUIRE(wrong_name_reset.error == IdentityError::Unauthorized);
    REQUIRE(identity.ValidateSession(owner_session_for_recovery.value.id).Ok());

    auto recovered = identity.ResetOwnerCredentialForRecovery(
        "owner", "recovered-secret");
    REQUIRE(recovered.Ok());
    REQUIRE(recovered.value == boot.value);
    REQUIRE(identity.ValidateSession(owner_session_for_recovery.value.id).error ==
            IdentityError::SessionRevoked);
    REQUIRE(identity.Authenticate("owner", "secret").error ==
            IdentityError::InvalidCredential);

    auto recovered_session = identity.Authenticate("owner", "recovered-secret");
    REQUIRE(recovered_session.Ok());
    auto preserved_owner = identity.GetPrincipal(boot.value);
    REQUIRE(preserved_owner.Ok());
    REQUIRE(preserved_owner.value.display_name == "owner");
    auto preserved_roles = identity.GetRoles(boot.value);
    REQUIRE(preserved_roles.Ok());
    REQUIRE(!preserved_roles.value.empty());
    REQUIRE(identity.Authenticate("alice", "alice-secret").Ok());

    std::cout << "identity_service_smoke_test: OK\n";
    return 0;
}
