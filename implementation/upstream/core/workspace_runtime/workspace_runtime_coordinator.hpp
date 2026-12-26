#pragma once

#include "../audit/audit_log.hpp"
#include "capability_gate.hpp"
#include "governance_service.hpp"
#include "workspace_runtime_provider.hpp"

#include <optional>

namespace sovereign::workspace_runtime
{

// The governance request must store this exact reference as Decision::evidence_ref.
// It binds the approval to one operation, payload, workspace, policy, and request ID.
std::string RuntimeAuthorizationEvidenceRef(
    const ProviderRequestContext& context,
    const RuntimeRequestPayload& payload);

struct RuntimeDispatchResult
{
    RuntimeProviderError error{RuntimeProviderError::Unavailable};
    ProviderReceipt receipt{};
    std::string result_output;
    [[nodiscard]] bool Ok() const noexcept { return error == RuntimeProviderError::Ok; }
};

// Core-owned dispatch boundary. It accepts only a Governance decision ID;
// authorization evidence is reconstructed from Core services and never trusted
// from caller-supplied request context.
class WorkspaceRuntimeCoordinator
{
public:
    WorkspaceRuntimeCoordinator(
        governance::GovernanceService& governance_service,
        capability::CapabilityGate& capability_gate,
        WorkspaceRuntimeProvider& provider,
        ProviderDescriptor trusted_descriptor,
        ProviderSession session,
        const ProviderTrustRegistry& trust_store,
        ProviderReceiptReplayGuard& replay_guard,
        audit::AuditLog& audit_log,
        ReceiptVerificationPolicy verification_policy = {});

    RuntimeDispatchResult Dispatch(
        const PrincipalId& actor,
        std::optional<governance::DecisionId> owner_decision,
        ProviderRequestContext context,
        RuntimeRequestPayload payload,
        std::uint64_t now_unix);

private:
    governance::GovernanceService& governance_;
    capability::CapabilityGate& capability_gate_;
    WorkspaceRuntimeProvider& provider_;
    ProviderDescriptor trusted_descriptor_;
    ProviderSession session_;
    const ProviderTrustRegistry& trust_store_;
    ProviderReceiptReplayGuard& replay_guard_;
    audit::AuditLog& audit_log_;
    ReceiptVerificationPolicy verification_policy_;
    Ed25519ProviderReceiptVerifier verifier_;
};

} // namespace sovereign::workspace_runtime
