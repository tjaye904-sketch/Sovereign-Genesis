#pragma once

#include "../cognitive/intent_types.hpp"
#include <cstdint>

namespace sovereign::product
{
class SovereignHost;

// Bridges Core-owned adapter-registry discovery into native typed capability
// discovery. The requester is fixed for the lifetime of this provider so the
// adapter scope is always evaluated against the exact principal that initiated
// the interaction. Unknown capability namespaces fail closed; there is no
// host-platform fallback.
class AdapterRegistryCapabilityDiscoveryProvider final
    : public cognitive::CapabilityDiscoveryProvider
{
public:
    explicit AdapterRegistryCapabilityDiscoveryProvider(
        const SovereignHost& host,
        PrincipalId requester,
        bool allow_test_only = false);

    [[nodiscard]] std::vector<cognitive::CapabilityCandidate> Discover(
        const cognitive::OperationRequirement& requirement) const override;

private:
    const SovereignHost& host_;
    PrincipalId requester_{};
    bool allow_test_only_{false};
};
} // namespace sovereign::product
