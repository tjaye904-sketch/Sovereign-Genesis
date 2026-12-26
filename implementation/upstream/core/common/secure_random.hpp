#pragma once

#include <cstdint>
#include <span>

namespace sovereign::common
{

using SecureRandomBytesProvider = int (*)(unsigned char*, int);

// Fills the complete output buffer from the operating-system CSPRNG.
// Returns false on provider failure or an unrepresentable request size.
[[nodiscard]] bool FillSecureRandomBytes(
    std::span<std::uint8_t> output,
    SecureRandomBytesProvider provider = nullptr) noexcept;

} // namespace sovereign::common
