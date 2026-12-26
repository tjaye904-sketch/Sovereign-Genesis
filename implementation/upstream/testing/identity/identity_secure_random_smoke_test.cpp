#include "identity_service.hpp"
#include "identity_store_memory.hpp"
#include "test_require.hpp"

#include <atomic>
#include <cstdint>
#include <iostream>

using namespace sovereign::identity;

namespace
{
std::atomic<int> g_call_count{0};
std::atomic<int> g_fail_at_call{-1};

void FailAt(int call)
{
    g_call_count.store(0);
    g_fail_at_call.store(call);
}

int TestRandomBytes(unsigned char* output, int size)
{
    const int call = g_call_count.fetch_add(1) + 1;
    if (call == g_fail_at_call.load())
    {
        return 0;
    }
    for (int i = 0; i < size; ++i)
    {
        output[i] = static_cast<unsigned char>(0x31 + (i & 0x3F));
    }
    return 1;
}
}

int main()
{
    const auto config = DefaultIdentityConfig();

    // Principal-ID entropy failure must not persist an Owner record.
    MemoryIdentityStore id_store;
    REQUIRE(id_store.Open({}) == IdentityError::Ok);
    IdentityService id_failure(id_store, config, nullptr, &TestRandomBytes);
    FailAt(1);
    const auto id_result = id_failure.BootstrapOwner("owner", "secret");
    REQUIRE(id_result.error == IdentityError::EntropyUnavailable);
    const auto id_owner = id_store.FindOwner();
    REQUIRE(id_owner.Ok() && !id_owner.value.has_value());
    const auto id_principals = id_store.ListPrincipals();
    REQUIRE(id_principals.Ok() && id_principals.value.empty());

    // Argon2 salt failure must occur before principal persistence.
    MemoryIdentityStore salt_store;
    REQUIRE(salt_store.Open({}) == IdentityError::Ok);
    IdentityService salt_failure(salt_store, config, nullptr, &TestRandomBytes);
    FailAt(2); // principal ID succeeds; verifier salt fails
    const auto salt_result = salt_failure.BootstrapOwner("owner", "secret");
    REQUIRE(salt_result.error == IdentityError::EntropyUnavailable);
    const auto salt_principals = salt_store.ListPrincipals();
    REQUIRE(salt_principals.Ok() && salt_principals.value.empty());

    // Exercise session IDs, principal creation, credential changes, and recovery
    // with the same injectable CSPRNG boundary.
    MemoryIdentityStore store;
    REQUIRE(store.Open({}) == IdentityError::Ok);
    IdentityService identity(store, config, nullptr, &TestRandomBytes);

    FailAt(-1);
    const auto owner = identity.BootstrapOwner("owner", "secret");
    REQUIRE(owner.Ok());

    FailAt(1);
    const auto session_failure = identity.Authenticate("owner", "secret");
    REQUIRE(session_failure.error == IdentityError::EntropyUnavailable);
    const auto no_sessions = store.ListSessions(owner.value);
    REQUIRE(no_sessions.Ok() && no_sessions.value.empty());

    FailAt(-1);
    const auto session = identity.Authenticate("owner", "secret");
    REQUIRE(session.Ok());

    FailAt(2); // New principal ID succeeds; Argon2 salt fails.
    const auto operator_failure = identity.CreateOperator(
        session.value.id, "operator", "operator-secret");
    REQUIRE(operator_failure.error == IdentityError::EntropyUnavailable);
    const auto principals_after_failure = store.ListPrincipals();
    REQUIRE(principals_after_failure.Ok());
    REQUIRE(principals_after_failure.value.size() == 1);

    FailAt(1);
    const auto credential_failure = identity.ChangeCredential(
        session.value.id, "secret", "replacement-secret");
    REQUIRE(credential_failure.error == IdentityError::EntropyUnavailable);

    FailAt(-1);
    REQUIRE(identity.Authenticate("owner", "secret").Ok());
    REQUIRE(identity.Authenticate("owner", "replacement-secret").error ==
            IdentityError::InvalidCredential);

    FailAt(1);
    const auto recovery_failure = identity.GenerateRecoveryCodes(session.value.id);
    REQUIRE(recovery_failure.error == IdentityError::EntropyUnavailable);
    const auto recovery_verifier = store.GetCredentialVerifier(
        owner.value, CredentialType::RecoveryCodes);
    REQUIRE(!recovery_verifier.Ok());

    std::cout << "identity_secure_random_smoke_test: OK\n";
    return 0;
}
