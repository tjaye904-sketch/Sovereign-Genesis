#include "secure_random.hpp"
#include "test_require.hpp"

#include <array>
#include <cstdint>
#include <iostream>

namespace
{
int FillPattern(unsigned char* output, int size)
{
    for (int i = 0; i < size; ++i)
    {
        output[i] = static_cast<unsigned char>(0xA0 + (i & 0x0F));
    }
    return 1;
}

int FailProvider(unsigned char* output, int size)
{
    if (size > 0)
    {
        output[0] = 0xEE; // simulate a provider that partially writes before failure
    }
    return 0;
}
}

int main()
{
    using sovereign::common::FillSecureRandomBytes;

    std::array<std::uint8_t, 16> bytes{};
    REQUIRE(FillSecureRandomBytes(bytes, &FillPattern));
    REQUIRE(bytes.front() == 0xA0);
    REQUIRE(bytes.back() == 0xAF);

    bytes.fill(0x5A);
    REQUIRE(!FillSecureRandomBytes(bytes, &FailProvider));
    REQUIRE(bytes.front() == 0); // failed partial output is securely cleared
    REQUIRE(bytes.back() == 0);

    std::span<std::uint8_t> empty;
    REQUIRE(FillSecureRandomBytes(empty, &FailProvider));

    std::cout << "secure_random_smoke_test: OK\n";
    return 0;
}
