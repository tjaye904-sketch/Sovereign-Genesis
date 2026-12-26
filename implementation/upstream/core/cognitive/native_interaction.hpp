#pragma once

#include "cognitive_service.hpp"

#include <optional>
#include <string>
#include <vector>

namespace sovereign::cognitive
{

enum class IntentInterpretationStatus : std::uint8_t
{
    Complete = 0,
    NeedsClarification = 1,
    Unavailable = 2,
    Unsupported = 3
};

struct NativeInteractionRequest
{
    PrincipalId requester{};
    std::string objective;
    std::string workspace_scope;
    std::vector<IntentConstraint> constraints;
    std::vector<IntentResourceScope> resource_scopes;
};

struct IntentInterpretation
{
    IntentInterpretationStatus status{IntentInterpretationStatus::Unavailable};
    IntentPlan plan;
    std::vector<std::string> clarification_questions;
    std::string detail;
};

// Interpretation is descriptive only. It cannot discover capabilities, grant
// authorization, approve governance, or execute operations.
class IntentInterpreter
{
public:
    virtual ~IntentInterpreter() = default;
    virtual IntentInterpretation Interpret(
        const NativeInteractionRequest& request) const = 0;
};

struct InteractionAuditEvent
{
    AnalysisId interaction_id{};
    PrincipalId actor{};
    std::string event_type;
    std::string outcome;
    std::string intent_plan_sha256;
    std::string execution_plan_sha256;
    std::string decision_ref;
    std::string detail;
    std::vector<std::string> evidence_refs;
    std::uint64_t occurred_unix_seconds{0};
};

class InteractionAuditSink
{
public:
    virtual ~InteractionAuditSink() = default;
    // Returns false when the event was not durably accepted.
    virtual bool Append(const InteractionAuditEvent& event) = 0;
};

enum class NativeInteractionStatus : std::uint8_t
{
    InvalidRequest = 0,
    NeedsClarification = 1,
    InterpretationUnavailable = 2,
    InvalidIntent = 3,
    CapabilityBlocked = 4,
    GovernanceBlocked = 5,
    AwaitingOwnerApproval = 6,
    ReadyForExecution = 7,
    Completed = 8,
    ExecutionFailed = 9,
    ReplayBlocked = 10,
    AuditUnavailable = 11,
    AuditIncomplete = 12,
    ExecutionIndeterminate = 13,
    Unsupported = 14,
    ApprovalRejected = 15,
    ApprovalCancelled = 16
};

// A prepared interaction is immutable to callers. Its audit-ready marker is
// set only after the preparation and governance-request events are persisted.
class PreparedInteraction
{
public:
    [[nodiscard]] const AnalysisId& InteractionId() const noexcept;
    [[nodiscard]] const IntentPlan& Intent() const noexcept;
    [[nodiscard]] const IntentCapabilityAssessment& CapabilityAssessment() const noexcept;
    [[nodiscard]] const ExecutionSequence& Sequence() const noexcept;
    [[nodiscard]] const std::string& IntentPlanSha256() const noexcept;
    [[nodiscard]] const std::string& ExecutionPlanSha256() const noexcept;
    [[nodiscard]] const sovereign::governance::DecisionId& Decision() const noexcept;
    [[nodiscard]] bool AuditReady() const noexcept;

private:
    friend class NativeInteractionEngine;

    AnalysisId interaction_id_{};
    IntentPlan intent_plan_;
    IntentCapabilityAssessment capability_assessment_;
    ExecutionSequence sequence_;
    std::string intent_plan_sha256_;
    std::string execution_plan_sha256_;
    sovereign::governance::DecisionId decision_id_{};
    bool audit_ready_{false};
};

struct NativeInteractionOutcome
{
    NativeInteractionStatus status{NativeInteractionStatus::InvalidRequest};
    CognitiveError cognitive_error{CognitiveError::Ok};
    std::string detail;
    AnalysisId interaction_id{};
    std::string intent_plan_sha256;
    std::string execution_plan_sha256;
    sovereign::governance::DecisionId decision_id{};
    std::vector<std::string> clarification_questions;
    std::vector<std::string> assumptions;
    std::vector<CapabilityRequirementAssessment> capability_assessments;
    std::optional<PreparedInteraction> prepared;
    std::optional<ExecutionSequence> execution;
    bool audit_recorded{false};
};

class NativeInteractionEngine
{
public:
    NativeInteractionEngine(
        CognitiveService& cognitive,
        const IntentInterpreter& interpreter,
        const CapabilityDiscoveryProvider& discovery,
        const CapabilityAuthorizationProvider& authorization,
        InteractionAuditSink& audit,
        common::SecureRandomBytesProvider random_bytes_provider = nullptr);

    // Prepares a typed, scoped operation sequence. This method never executes.
    [[nodiscard]] NativeInteractionOutcome Prepare(
        const NativeInteractionRequest& request);

    // Execution is a separate explicit call and requires a fresh Owner-approved
    // governance decision, current capability authorization, verification,
    // durable replay protection, and a successful pre-dispatch audit append.
    [[nodiscard]] NativeInteractionOutcome ExecuteApproved(
        const PreparedInteraction& prepared,
        const StepExecutor& executor,
        const StepVerifier& verifier,
        ExecutionReplayLedger& replay_ledger);

private:
    static std::uint64_t NowUnixSeconds();
    bool AppendAudit(const InteractionAuditEvent& event) const noexcept;

    CognitiveService& cognitive_;
    const IntentInterpreter& interpreter_;
    const CapabilityDiscoveryProvider& discovery_;
    const CapabilityAuthorizationProvider& authorization_;
    InteractionAuditSink& audit_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
};

} // namespace sovereign::cognitive
