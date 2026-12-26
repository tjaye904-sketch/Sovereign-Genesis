#include "identity_totp.hpp"
#include "test_require.hpp"
#include <chrono>
#include <iostream>
using namespace sovereign::identity;
namespace
{
int FailRandomBytes(unsigned char*, int) { return 0; }
}
int main()
{
    auto generated = totp::RandomSecret(20);
    REQUIRE(generated.Ok());
    auto raw = generated.value;
    auto b32 = totp::Base32Encode(raw);
    REQUIRE(!b32.empty());
    auto dec = totp::Base32Decode(b32);
    REQUIRE(dec.size() == raw.size());
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
    // deterministic: empty secret fails
    REQUIRE(!totp::VerifyCode("", "123456", now));
    auto failed_random = totp::RandomSecret(20, &FailRandomBytes);
    REQUIRE(!failed_random.Ok());
    REQUIRE(failed_random.error == IdentityError::EntropyUnavailable);
    REQUIRE(failed_random.value.empty());
    auto uri = totp::ProvisioningUri(b32, "owner");
    REQUIRE(uri.find("otpauth://totp/") == 0);
    std::cout << "identity_totp_smoke_test: OK\n";
    return 0;
}
