#pragma once

#include "../audit/audit_log.hpp"
#include "../cognitive/orchestration_engine.hpp"
#include "../governance/governance_service.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <string>

namespace sovereign::product
{

enum class ExecutionReconciliationError : std::uint8_t
{
    Ok = 0,
    InvalidInput,
    LedgerUnavailable,
    NotIndeterminate,
    EvidenceUnavailable,
    EvidenceInvalid,
    OwnerDecisionUnavailable,
    OwnerApprovalRequired,
    OwnerDecisionMismatch,
    AuditUnavailable,
    LedgerCommitFailed,
    AuditIncompleteAfterCommit
};

struct ExecutionReconciliationObservation
{
    cognitive::ExecutionIndeterminateResolution resolution{
        cognitive::ExecutionIndeterminateResolution::OperationNotCompleted};
    std::string evidence_ref;
    std::string evidence_sha256;
    std::string provenance;
    std::uint64_t observed_at_unix_seconds{0};
    std::string verification_detail;
};

// Implementations must inspect the operation's independently observable state.
// They must not infer completion from the provider's own receipt or response.
class ExecutionReconciliationEvidenceInspector
{
public:
    virtual ~ExecutionReconciliationEvidenceInspector() = default;

    [[nodiscard]] virtual std::expected<
        ExecutionReconciliationObservation, ExecutionReconciliationError>
    Inspect(
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        const cognitive::ExecutionDispatchIntent& dispatch_intent) const = 0;
};

struct ExecutionReconciliationPreparation
{
    ExecutionReconciliationError error{ExecutionReconciliationError::Ok};
    ExecutionReconciliationObservation observation;
    std::string decision_summary;

    [[nodiscard]] bool Ok() const noexcept
    {
        return error == ExecutionReconciliationError::Ok;
    }
};

// Core-owned two-phase reconciliation. Prepare produces a deterministic,
// evidence-bound Owner approval request. Reconcile re-inspects the state,
// validates the exact explicit Owner decision, then commits the one-way ledger
// transition. It never reopens an execution claim or authorizes a retry.
class ExecutionReconciliationService
{
public:
    using Clock = std::function<std::uint64_t()>;

    ExecutionReconciliationService(
        governance::GovernanceService& governance,
        audit::AuditLog& audit,
        Clock clock = {});

    [[nodiscard]] ExecutionReconciliationPreparation Prepare(
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        const cognitive::ExecutionReplayLedger& ledger,
        const ExecutionReconciliationEvidenceInspector& inspector) const;

    [[nodiscard]] ExecutionReconciliationError Reconcile(
        const sovereign::PrincipalId& owner,
        const governance::DecisionId& owner_decision,
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        cognitive::ExecutionReplayLedger& ledger,
        const ExecutionReconciliationEvidenceInspector& inspector) const;

    [[nodiscard]] static std::string DecisionSummary(
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        const ExecutionReconciliationObservation& observation);

private:
    [[nodiscard]] std::uint64_t NowUnixSeconds() const;

    governance::GovernanceService& governance_;
    audit::AuditLog& audit_;
    Clock clock_;
};

} // namespace sovereign::product
