#pragma once

#include "cognitive_types.hpp"
#include "governance_service.hpp"
#include "intent_types.hpp"
#include "memory_engine.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace sovereign::cognitive
{

enum class ExecutionStatus : std::uint8_t
{
    Queued = 0,
    InProgress = 1,
    Blocked = 2,
    Completed = 3,
    Failed = 4,
    Indeterminate = 5
};

struct OrchestrationStep
{
    std::string action;
    std::string detail;
    bool requires_governance{false};
    ExecutionStatus status{ExecutionStatus::Queued};
    std::string evidence_ref;
    std::string verification_detail;
    bool has_operation_requirement{false};
    OperationRequirement operation_requirement;
    std::string candidate_id;
    std::string provider_id;
    std::string authorization_decision_ref;
};

struct ExecutionSequence
{
    AnalysisId id{};
    PrincipalId requester{};
    std::string goal;
    std::vector<OrchestrationStep> steps;
    std::array<std::uint8_t, 16> decision_id{};
    std::string plan_sha256;
    std::string intent_plan_sha256;
    std::vector<OperationRequirement> operation_requirements;
    std::vector<CapabilityBinding> capability_bindings;
    ExecutionStatus status{ExecutionStatus::Queued};
    std::uint64_t created_unix_seconds{0};
};

// Canonical digest used by the orchestration engine and the final dispatch
// boundary. Callers cannot substitute a caller-authored plan digest.
[[nodiscard]] std::string ComputeExecutionSequenceSha256(const ExecutionSequence& sequence);

enum class StepDispatchState : std::uint8_t
{
    NotDispatched = 0,
    Dispatched = 1,
    Unknown = 2
};

struct StepExecutionReceipt
{
    bool completed{false};
    std::string detail;
    std::string evidence_ref;
    StepDispatchState dispatch_state{StepDispatchState::NotDispatched};
};

struct StepVerificationResult
{
    bool verified{false};
    std::string detail;
    std::string evidence_ref;
};

// Execution and verification are distinct injected interfaces. The verifier
// independently inspects evidence and cannot be supplied as an executor callback.
using StepExecutor = std::function<StepExecutionReceipt(const OrchestrationStep&)>;

class StepVerifier
{
public:
    virtual ~StepVerifier() = default;
    virtual StepVerificationResult Verify(
        const OrchestrationStep& step,
        const StepExecutionReceipt& receipt) const = 0;
};

struct ExecutionLedgerKey
{
    std::string plan_sha256;
    std::array<std::uint8_t, 16> decision_id{};
};

enum class ExecutionLedgerState : std::uint8_t
{
    InProgress = 0,
    Completed = 1,
    Failed = 2,
    Indeterminate = 3
};

enum class ExecutionIndeterminateResolution : std::uint8_t
{
    OperationCompleted = 1,
    OperationNotCompleted = 2
};

enum class ExecutionDispatchIntentState : std::uint8_t
{
    Pending = 0,
    Indeterminate = 1,
    ReconciledCompleted = 2,
    ReconciledNotCompleted = 3
};

struct ExecutionDispatchIntent
{
    std::string request_id;
    std::string idempotency_key;
    std::string adapter_id;
    std::string descriptor_sha256;
    std::string payload_sha256;
    std::uint64_t trust_generation{0};
    ExecutionDispatchIntentState state{ExecutionDispatchIntentState::Pending};
};

enum class ExecutionLedgerError : std::uint8_t
{
    Ok = 0,
    AlreadyClaimed,
    InvalidArgument,
    NotFound,
    InvalidState,
    Conflict,
    StorageFailure
};

struct ExecutionLedgerStepRecord
{
    std::size_t step_index{0};
    std::string evidence_ref;
    std::string verification_detail;
};

struct ExecutionLedgerRecord
{
    ExecutionLedgerState state{ExecutionLedgerState::InProgress};
    std::size_t step_count{0};
    std::size_t next_step_index{0};
    std::string failure_detail;
    std::optional<std::size_t> indeterminate_step_index;
    std::optional<ExecutionIndeterminateResolution> indeterminate_resolution;
    std::string reconciliation_evidence_ref;
    std::string reconciliation_detail;
    std::optional<ExecutionDispatchIntent> dispatch_intent;
    std::vector<ExecutionLedgerStepRecord> verified_steps;
};

struct ExecutionLedgerReadResult
{
    ExecutionLedgerError error{ExecutionLedgerError::Ok};
    std::optional<ExecutionLedgerRecord> record;
};

// Durable replay protection is injected from the operational persistence layer.
// Claim is atomic and must persist before any executor can be invoked. An
// InProgress record surviving restart is deliberately not auto-replayed.
class ExecutionReplayLedger
{
public:
    virtual ~ExecutionReplayLedger() = default;
    // Reconciliation is permitted only against a crash-safe durable ledger.
    [[nodiscard]] virtual bool Durable() const noexcept { return false; }
    virtual ExecutionLedgerError Claim(
        const ExecutionLedgerKey& key, std::size_t step_count) = 0;
    // Persists the provider idempotency key and dispatch identity before Invoke.
    // A surviving pending intent is treated as Indeterminate after restart.
    virtual ExecutionLedgerError RecordDispatchIntent(
        const ExecutionLedgerKey& key,
        std::size_t step_index,
        const ExecutionDispatchIntent& intent) = 0;
    virtual ExecutionLedgerError RecordVerifiedStep(
        const ExecutionLedgerKey& key,
        std::size_t step_index,
        const std::string& evidence_ref,
        const std::string& verification_detail) = 0;
    virtual ExecutionLedgerError Complete(const ExecutionLedgerKey& key) = 0;
    virtual ExecutionLedgerError Fail(
        const ExecutionLedgerKey& key, const std::string& detail) = 0;
    virtual ExecutionLedgerError MarkIndeterminate(
        const ExecutionLedgerKey& key, std::size_t step_index, const std::string& detail) = 0;
    // Called only by a Core-owned reconciliation path after independent state
    // inspection and the required Owner authorization. This never reopens a claim.
    virtual ExecutionLedgerError ResolveIndeterminate(
        const ExecutionLedgerKey& key,
        std::size_t step_index,
        ExecutionIndeterminateResolution resolution,
        const std::string& evidence_ref,
        const std::string& verification_detail) = 0;
    virtual ExecutionLedgerReadResult Read(const ExecutionLedgerKey& key) const = 0;
};

class OrchestrationEngine
{
public:
    explicit OrchestrationEngine(
        sovereign::governance::GovernanceService* governance = nullptr,
        sovereign::memory::MemoryEngine* memory = nullptr,
        common::SecureRandomBytesProvider provider = nullptr);

    Result<ExecutionSequence> BuildSequence(const ExecutionPlan& plan);
    Result<ExecutionSequence> BuildSequence(
        const ExecutionPlan& plan,
        const IntentPlan& intent_plan,
        const IntentCapabilityAssessment& capability_assessment);
    Result<ExecutionSequence> ExecuteApprovedPlan(
        const ExecutionSequence& sequence,
        const sovereign::governance::DecisionId& decision_id,
        const StepExecutor& executor,
        const StepVerifier* verifier,
        ExecutionReplayLedger& replay_ledger);
    Result<ExecutionSequence> ExecuteApprovedPlan(
        const ExecutionSequence& sequence,
        const sovereign::governance::DecisionId& decision_id,
        const StepExecutor& executor,
        const StepVerifier* verifier,
        const CapabilityAuthorizationProvider* authorization_provider,
        ExecutionReplayLedger& replay_ledger);

private:
    Result<ExecutionSequence> BuildSequenceInternal(
        const ExecutionPlan& plan,
        const IntentPlan* intent_plan,
        const IntentCapabilityAssessment* capability_assessment);
    Result<AnalysisId> NewId() const;
    static std::uint64_t NowUnixSeconds();

    sovereign::governance::GovernanceService* governance_;
    sovereign::memory::MemoryEngine* memory_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
};

} // namespace sovereign::cognitive
