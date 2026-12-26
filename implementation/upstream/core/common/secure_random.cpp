#include "secure_random.hpp"

#include <climits>
#include <openssl/crypto.h>
#include <openssl/rand.h>

namespace sovereign::common
{

bool FillSecureRandomBytes(
    std::span<std::uint8_t> output,
    SecureRandomBytesProvider provider) noexcept
{
    if (output.empty())
    {
        return true;
    }
    if (output.size() > static_cast<std::size_t>(INT_MAX))
    {
        return false;
    }

    const auto fill = provider != nullptr ? provider : &RAND_bytes;
    if (fill(output.data(), static_cast<int>(output.size())) != 1)
    {
        OPENSSL_cleanse(output.data(), output.size());
        return false;
    }
    return true;
}

} // namespace sovereign::common
