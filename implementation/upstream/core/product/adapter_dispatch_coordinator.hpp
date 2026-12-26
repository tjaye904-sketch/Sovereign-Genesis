#pragma once

#include "../adapter_registry/adapter_registry.hpp"
#include "../cognitive/orchestration_engine.hpp"
#include "../cognitive/intent_types.hpp"
#include "../governance/governance_service.hpp"
#include "audit_log.hpp"

#include <cstdint>
#include <functional>
#include <string>

namespace sovereign::product
{

// Core-owned final dispatch boundary for provider-neutral adapters. Discovery
// remains descriptive; this service revalidates authorization and trust, writes
// audit + durable idempotency intent, and only then invokes the provider.
class AdapterDispatchCoordinator
{
public:
    using Clock = std::function<std::uint64_t()>;

    AdapterDispatchCoordinator(
        const adapter_registry::AdapterProviderCatalog& catalog,
        const adapter_registry::AdapterDiscoveryService& discovery,
        const adapters::AdapterTrustRegistry& trust_registry,
        governance::GovernanceService& governance,
        audit::AuditLog& audit,
        Clock clock = {});

    [[nodiscard]] cognitive::StepExecutionReceipt Dispatch(
        const cognitive::ExecutionSequence& sequence,
        const governance::DecisionId& owner_decision,
        const cognitive::OrchestrationStep& step,
        const cognitive::CapabilityAuthorizationProvider& authorization,
        cognitive::ExecutionReplayLedger& replay_ledger) const;

private:
    [[nodiscard]] std::uint64_t NowUnixSeconds() const;

    const adapter_registry::AdapterProviderCatalog& catalog_;
    const adapter_registry::AdapterDiscoveryService& discovery_;
    const adapters::AdapterTrustRegistry& trust_registry_;
    governance::GovernanceService& governance_;
    audit::AuditLog& audit_;
    Clock clock_;
};

} // namespace sovereign::product
