#pragma once

#include <cstdint>

namespace sovereign
{

enum class RuntimeServiceStartError : std::uint8_t
{
    AlreadyRunning,
    EntropyUnavailable,
    SubscriptionRejected
};

} // namespace sovereign
