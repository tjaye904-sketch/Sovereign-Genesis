#include "execution_reconciliation_service.hpp"

#include "../common/principal_id.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <string_view>
#include <utility>

namespace sovereign::product
{
namespace
{

constexpr std::string_view kReconciliationAction = "execution.reconcile";

void AppendField(std::string& output, std::string_view value)
{
    output += std::to_string(value.size());
    output.push_back(':');
    output.append(value);
    output.push_back('|');
}

std::string DecisionReference(const governance::DecisionId& id)
{
    return sovereign::ToHex(id.bytes);
}

bool IsHexDigest(std::string_view value)
{
    return value.size() == 64 &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return std::isxdigit(c) != 0;
        });
}

bool ValidText(std::string_view value, std::size_t maximum = 2048)
{
    if (value.empty() || value.size() > maximum)
        return false;
    return std::any_of(value.begin(), value.end(), [](unsigned char c) {
        return std::isspace(c) == 0;
    });
}

bool ValidObservation(const ExecutionReconciliationObservation& observation)
{
    return
        (observation.resolution ==
            cognitive::ExecutionIndeterminateResolution::OperationCompleted ||
         observation.resolution ==
            cognitive::ExecutionIndeterminateResolution::OperationNotCompleted) &&
        ValidText(observation.evidence_ref, 1024) &&
        IsHexDigest(observation.evidence_sha256) &&
        ValidText(observation.provenance, 512) &&
        observation.observed_at_unix_seconds != 0 &&
        ValidText(observation.verification_detail, 2048);
}

std::string ResolutionName(cognitive::ExecutionIndeterminateResolution resolution)
{
    switch (resolution)
    {
    case cognitive::ExecutionIndeterminateResolution::OperationCompleted:
        return "operation_completed";
    case cognitive::ExecutionIndeterminateResolution::OperationNotCompleted:
        return "operation_not_completed";
    }
    return "invalid";
}

std::string EvidenceDetail(const ExecutionReconciliationObservation& observation)
{
    return "sha256=" + observation.evidence_sha256 +
        ";provenance=" + observation.provenance +
        ";observed_at=" + std::to_string(observation.observed_at_unix_seconds) +
        ";verification=" + observation.verification_detail;
}

} // namespace

ExecutionReconciliationService::ExecutionReconciliationService(
    governance::GovernanceService& governance,
    audit::AuditLog& audit,
    Clock clock)
    : governance_(governance),
      audit_(audit),
      clock_(std::move(clock))
{
}

std::uint64_t ExecutionReconciliationService::NowUnixSeconds() const
{
    if (clock_)
        return clock_();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

std::string ExecutionReconciliationService::DecisionSummary(
    const cognitive::ExecutionLedgerKey& key,
    std::size_t step_index,
    const ExecutionReconciliationObservation& observation)
{
    std::string summary;
    AppendField(summary, "sovereign.execution-reconciliation.v1");
    AppendField(summary, key.plan_sha256);
    AppendField(summary, sovereign::ToHex(key.decision_id));
    AppendField(summary, std::to_string(step_index));
    AppendField(summary, ResolutionName(observation.resolution));
    AppendField(summary, observation.evidence_ref);
    AppendField(summary, observation.evidence_sha256);
    AppendField(summary, observation.provenance);
    AppendField(summary, std::to_string(observation.observed_at_unix_seconds));
    AppendField(summary, observation.verification_detail);
    return summary;
}

ExecutionReconciliationPreparation ExecutionReconciliationService::Prepare(
    const cognitive::ExecutionLedgerKey& key,
    std::size_t step_index,
    const cognitive::ExecutionReplayLedger& ledger,
    const ExecutionReconciliationEvidenceInspector& inspector) const
{
    ExecutionReconciliationPreparation preparation;
    if (!ValidText(key.plan_sha256, 128) ||
        std::all_of(key.decision_id.begin(), key.decision_id.end(),
            [](std::uint8_t value) { return value == 0; }))
    {
        preparation.error = ExecutionReconciliationError::InvalidInput;
        return preparation;
    }

    if (!ledger.Durable())
    {
        preparation.error = ExecutionReconciliationError::LedgerUnavailable;
        return preparation;
    }

    const auto read = ledger.Read(key);
    if (read.error != cognitive::ExecutionLedgerError::Ok || !read.record.has_value())
    {
        preparation.error = ExecutionReconciliationError::LedgerUnavailable;
        return preparation;
    }

    const auto& record = *read.record;
    if (record.state != cognitive::ExecutionLedgerState::Indeterminate ||
        step_index >= record.step_count ||
        record.next_step_index != step_index ||
        record.indeterminate_step_index != std::optional<std::size_t>(step_index) ||
        !record.dispatch_intent.has_value() ||
        record.dispatch_intent->state !=
            cognitive::ExecutionDispatchIntentState::Indeterminate ||
        !ValidText(record.dispatch_intent->request_id, 256) ||
        !ValidText(record.dispatch_intent->idempotency_key, 256) ||
        !ValidText(record.dispatch_intent->adapter_id, 128) ||
        !IsHexDigest(record.dispatch_intent->descriptor_sha256) ||
        !IsHexDigest(record.dispatch_intent->payload_sha256) ||
        record.dispatch_intent->trust_generation == 0)
    {
        preparation.error = ExecutionReconciliationError::NotIndeterminate;
        return preparation;
    }

    std::expected<ExecutionReconciliationObservation, ExecutionReconciliationError>
        inspected = std::unexpected(ExecutionReconciliationError::EvidenceUnavailable);
    try
    {
        inspected = inspector.Inspect(key, step_index, *record.dispatch_intent);
    }
    catch (...)
    {
        preparation.error = ExecutionReconciliationError::EvidenceUnavailable;
        return preparation;
    }
    if (!inspected)
    {
        preparation.error = inspected.error();
        return preparation;
    }
    if (!ValidObservation(*inspected))
    {
        preparation.error = ExecutionReconciliationError::EvidenceInvalid;
        return preparation;
    }

    preparation.observation = *inspected;
    preparation.decision_summary = DecisionSummary(key, step_index, *inspected);
    if (!ValidText(preparation.decision_summary, 8192))
    {
        preparation.error = ExecutionReconciliationError::EvidenceInvalid;
        return preparation;
    }
    preparation.error = ExecutionReconciliationError::Ok;
    return preparation;
}

ExecutionReconciliationError ExecutionReconciliationService::Reconcile(
    const sovereign::PrincipalId& owner,
    const governance::DecisionId& owner_decision,
    const cognitive::ExecutionLedgerKey& key,
    std::size_t step_index,
    cognitive::ExecutionReplayLedger& ledger,
    const ExecutionReconciliationEvidenceInspector& inspector) const
{
    if (sovereign::IsNil(owner))
        return ExecutionReconciliationError::OwnerApprovalRequired;

    const auto preparation = Prepare(key, step_index, ledger, inspector);
    if (!preparation.Ok())
        return preparation.error;

    const auto decision = governance_.Get(owner_decision);
    if (!decision.Ok())
        return ExecutionReconciliationError::OwnerDecisionUnavailable;

    const auto& approved = decision.value;
    if (approved.action != kReconciliationAction ||
        approved.status != governance::DecisionStatus::Approved ||
        approved.resolved_by != owner ||
        approved.resolved_by_role != governance::GovernanceRole::Owner ||
        approved.is_auto_approved ||
        approved.is_override ||
        approved.resolved_unix_seconds == 0 ||
        !ValidText(approved.resolution_reason, 1024) ||
        approved.revoked_unix_seconds != 0 ||
        !sovereign::IsNil(approved.revoked_by) ||
        approved.evidence_ref != preparation.observation.evidence_ref ||
        approved.summary != preparation.decision_summary)
    {
        return approved.status != governance::DecisionStatus::Approved ||
            approved.resolved_by_role != governance::GovernanceRole::Owner ||
            approved.resolved_by != owner || approved.is_auto_approved
            ? ExecutionReconciliationError::OwnerApprovalRequired
            : ExecutionReconciliationError::OwnerDecisionMismatch;
    }

    const auto chain = audit_.VerifyChain();
    if (!chain.Ok() || !chain.value)
        return ExecutionReconciliationError::AuditUnavailable;

    const auto now = NowUnixSeconds();
    if (now == 0)
        return ExecutionReconciliationError::InvalidInput;

    const auto detail =
        "decision=" + DecisionReference(owner_decision) +
        ";plan=" + key.plan_sha256 +
        ";execution_decision=" + sovereign::ToHex(key.decision_id) +
        ";step=" + std::to_string(step_index) +
        ";resolution=" + ResolutionName(preparation.observation.resolution) +
        ";evidence_sha256=" + preparation.observation.evidence_sha256;

    audit::AuditEntry intent;
    intent.unix_seconds = now;
    intent.category = "executor";
    intent.action = "execution.reconciliation.intent";
    intent.actor = owner;
    intent.subject = key.plan_sha256;
    intent.detail = detail;
    if (!audit_.Append(intent).Ok())
        return ExecutionReconciliationError::AuditUnavailable;

    const auto resolved = ledger.ResolveIndeterminate(
        key, step_index, preparation.observation.resolution,
        preparation.observation.evidence_ref,
        EvidenceDetail(preparation.observation));
    if (resolved != cognitive::ExecutionLedgerError::Ok)
    {
        audit::AuditEntry failed;
        failed.unix_seconds = NowUnixSeconds();
        failed.category = "executor";
        failed.action = "execution.reconciliation.failed";
        failed.actor = owner;
        failed.subject = key.plan_sha256;
        failed.detail = detail + ";ledger_error=" +
            std::to_string(static_cast<unsigned>(resolved));
        static_cast<void>(audit_.Append(failed));
        return ExecutionReconciliationError::LedgerCommitFailed;
    }

    audit::AuditEntry committed;
    committed.unix_seconds = NowUnixSeconds();
    committed.category = "executor";
    committed.action = "execution.reconciliation.committed";
    committed.actor = owner;
    committed.subject = key.plan_sha256;
    committed.detail = detail;
    if (!audit_.Append(committed).Ok())
        return ExecutionReconciliationError::AuditIncompleteAfterCommit;

    return ExecutionReconciliationError::Ok;
}

} // namespace sovereign::product
