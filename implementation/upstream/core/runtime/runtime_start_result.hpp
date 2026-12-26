#pragma once

#include <cstdint>

namespace sovereign
{

enum class RuntimeStartError : std::uint8_t
{
    BuiltInServiceRegistrationFailed,
    LifecycleTransitionRejected,
    ServiceStartupFailed,
    ServiceEndpointAlreadyRunning,
    EntropyUnavailable,
    SubscriptionRejected
};

} // namespace sovereign
