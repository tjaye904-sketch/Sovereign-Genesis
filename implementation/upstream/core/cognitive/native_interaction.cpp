#include "native_interaction.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace sovereign::cognitive
{
namespace
{

bool IsZero(const PrincipalId& id)
{
    return std::all_of(id.bytes.begin(), id.bytes.end(), [](std::uint8_t value) {
        return value == 0;
    });
}

std::string Hex(const std::array<std::uint8_t, 16>& bytes)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const auto byte : bytes)
    {
        result.push_back(digits[(byte >> 4) & 0x0f]);
        result.push_back(digits[byte & 0x0f]);
    }
    return result;
}

std::string CognitiveErrorName(CognitiveError error)
{
    switch (error)
    {
    case CognitiveError::Ok: return "ok";
    case CognitiveError::InvalidArgument: return "invalid_argument";
    case CognitiveError::Unauthorized: return "unauthorized";
    case CognitiveError::GovernanceRequired: return "governance_required";
    case CognitiveError::NotApproved: return "not_approved";
    case CognitiveError::StorageFailure: return "storage_failure";
    case CognitiveError::EntropyUnavailable: return "entropy_unavailable";
    case CognitiveError::ExecutionUnavailable: return "execution_unavailable";
    case CognitiveError::ExecutionFailed: return "execution_failed";
    case CognitiveError::ExecutionIndeterminate: return "execution_indeterminate";
    case CognitiveError::VerificationFailed: return "verification_failed";
    case CognitiveError::ReplayDetected: return "replay_detected";
    case CognitiveError::PersistenceFailure: return "persistence_failure";
    case CognitiveError::IntegrityFailure: return "integrity_failure";
    case CognitiveError::AuthorizationRevalidationFailed:
        return "authorization_revalidation_failed";
    }
    return "unknown";
}

std::string DecisionRef(const sovereign::governance::DecisionId& id)
{
    return Hex(id.bytes);
}

bool MatchesRequest(const IntentPlan& plan, const NativeInteractionRequest& request)
{
    if (plan.intent.requester.bytes != request.requester.bytes
        || plan.intent.objective != request.objective
        || plan.intent.workspace_scope != request.workspace_scope
        || plan.intent.resource_scopes != request.resource_scopes
        || plan.intent.constraints.size() != request.constraints.size())
        return false;

    for (std::size_t index = 0; index < request.constraints.size(); ++index)
    {
        const auto& actual = plan.intent.constraints[index];
        const auto& expected = request.constraints[index];
        if (actual.kind != expected.kind || actual.statement != expected.statement)
            return false;
    }
    return true;
}

bool TopologicalRequirements(
    const std::vector<OperationRequirement>& requirements,
    std::vector<const OperationRequirement*>& ordered)
{
    ordered.clear();
    ordered.reserve(requirements.size());
    std::unordered_set<std::string> emitted;
    emitted.reserve(requirements.size());

    while (ordered.size() < requirements.size())
    {
        bool progress = false;
        for (const auto& requirement : requirements)
        {
            if (emitted.contains(requirement.requirement_id))
                continue;

            const bool dependencies_ready = std::all_of(
                requirement.dependency_ids.begin(),
                requirement.dependency_ids.end(),
                [&emitted](const std::string& dependency) {
                    return emitted.contains(dependency);
                });
            if (!dependencies_ready)
                continue;

            ordered.push_back(&requirement);
            emitted.insert(requirement.requirement_id);
            progress = true;
        }
        if (!progress)
            return false;
    }
    return true;
}

Result<ExecutionPlan> BuildExecutionPlan(const IntentPlan& intent_plan)
{
    Result<ExecutionPlan> result;
    std::vector<const OperationRequirement*> ordered;
    if (!TopologicalRequirements(intent_plan.requirements, ordered))
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    auto& plan = result.value;
    plan.id = intent_plan.intent.id;
    plan.requester = intent_plan.intent.requester;
    plan.goal = intent_plan.intent.objective;
    plan.confidence = std::clamp(1.0 - intent_plan.uncertainty, 0.0, 1.0);
    plan.uncertainty_notes = "typed intent uncertainty=" + std::to_string(intent_plan.uncertainty);
    plan.enrichment_status = "typed_intent";
    plan.created_unix_seconds = intent_plan.intent.created_unix_seconds;
    plan.steps.reserve(ordered.size());

    for (const auto* requirement : ordered)
    {
        PlanStep step;
        step.action = requirement->operation_id;
        step.detail = requirement->requirement_id;
        step.requires_governance = true;
        step.requirement_id = requirement->requirement_id;
        step.capability_id = requirement->capability_id;
        step.operation_id = requirement->operation_id;
        step.workspace_scope = requirement->workspace_scope;
        plan.steps.push_back(std::move(step));
    }
    return result;
}

bool OwnerApproved(const sovereign::governance::Decision& decision)
{
    return decision.status == sovereign::governance::DecisionStatus::Approved
        && decision.resolved_by_role == sovereign::governance::GovernanceRole::Owner
        && !decision.is_auto_approved
        && !IsZero(decision.resolved_by)
        && decision.revoked_unix_seconds == 0
        && IsZero(decision.revoked_by);
}

std::vector<std::string> EvidenceRefs(const ExecutionSequence& sequence)
{
    std::vector<std::string> refs;
    for (const auto& step : sequence.steps)
    {
        if (!step.evidence_ref.empty())
            refs.push_back(step.evidence_ref);
    }
    return refs;
}

std::string AssessmentSummary(const IntentCapabilityAssessment& assessment)
{
    std::string summary = "capability assessment did not authorize every requirement";
    for (const auto& requirement : assessment.Assessments())
    {
        summary += "; " + requirement.requirement_id
            + " status=" + std::to_string(static_cast<unsigned>(requirement.authorization.status))
            + " candidates=" + std::to_string(requirement.candidates.size())
            + " reason=" + requirement.authorization.detail;
    }
    return summary;
}

} // namespace

const AnalysisId& PreparedInteraction::InteractionId() const noexcept
{
    return interaction_id_;
}

const IntentPlan& PreparedInteraction::Intent() const noexcept
{
    return intent_plan_;
}

const IntentCapabilityAssessment& PreparedInteraction::CapabilityAssessment() const noexcept
{
    return capability_assessment_;
}

const ExecutionSequence& PreparedInteraction::Sequence() const noexcept
{
    return sequence_;
}

const std::string& PreparedInteraction::IntentPlanSha256() const noexcept
{
    return intent_plan_sha256_;
}

const std::string& PreparedInteraction::ExecutionPlanSha256() const noexcept
{
    return execution_plan_sha256_;
}

const sovereign::governance::DecisionId& PreparedInteraction::Decision() const noexcept
{
    return decision_id_;
}

bool PreparedInteraction::AuditReady() const noexcept
{
    return audit_ready_;
}

NativeInteractionEngine::NativeInteractionEngine(
    CognitiveService& cognitive,
    const IntentInterpreter& interpreter,
    const CapabilityDiscoveryProvider& discovery,
    const CapabilityAuthorizationProvider& authorization,
    InteractionAuditSink& audit,
    common::SecureRandomBytesProvider random_bytes_provider)
    : cognitive_(cognitive)
    , interpreter_(interpreter)
    , discovery_(discovery)
    , authorization_(authorization)
    , audit_(audit)
    , random_bytes_provider_(random_bytes_provider)
{
}

NativeInteractionOutcome NativeInteractionEngine::Prepare(
    const NativeInteractionRequest& request)
{
    NativeInteractionOutcome outcome;
    auto interaction_id = GenerateAnalysisId(random_bytes_provider_);
    if (!interaction_id.Ok())
    {
        outcome.status = NativeInteractionStatus::InvalidRequest;
        outcome.cognitive_error = interaction_id.error;
        outcome.detail = "could not allocate a secure interaction identifier";
        return outcome;
    }
    outcome.interaction_id = interaction_id.value;

    if (IsZero(request.requester) || request.objective.empty() || request.workspace_scope.empty())
    {
        outcome.status = NativeInteractionStatus::InvalidRequest;
        outcome.detail = "requester, objective, and workspace scope are required";
        return outcome;
    }

    InteractionAuditEvent event;
    event.interaction_id = outcome.interaction_id;
    event.actor = request.requester;
    event.event_type = "interaction.received";
    event.outcome = "accepted_for_interpretation";
    event.detail = "objective received; no capability or execution authority granted";
    event.occurred_unix_seconds = NowUnixSeconds();
    if (!AppendAudit(event))
    {
        outcome.status = NativeInteractionStatus::AuditUnavailable;
        outcome.detail = "audit sink did not durably record the interaction request";
        return outcome;
    }
    outcome.audit_recorded = true;

    IntentInterpretation interpretation;
    try
    {
        interpretation = interpreter_.Interpret(request);
    }
    catch (...)
    {
        outcome.status = NativeInteractionStatus::InterpretationUnavailable;
        outcome.detail = "intent interpreter failed";
        event.event_type = "intent.interpretation_failed";
        event.outcome = "unavailable";
        event.detail = "intent interpreter raised an exception";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    const bool has_questions = !interpretation.clarification_questions.empty();
    if (interpretation.status == IntentInterpretationStatus::NeedsClarification || has_questions)
    {
        const bool questions_valid = has_questions
            && std::all_of(
                interpretation.clarification_questions.begin(),
                interpretation.clarification_questions.end(),
                [](const std::string& question) { return !question.empty(); });
        if (!questions_valid)
        {
            outcome.status = NativeInteractionStatus::InterpretationUnavailable;
            outcome.detail = "interpreter requested clarification without a usable question";
            event.event_type = "intent.interpretation_failed";
            event.outcome = "invalid_clarification";
            event.detail = "clarification response was empty or malformed";
        }
        else
        {
            outcome.status = NativeInteractionStatus::NeedsClarification;
            outcome.detail = interpretation.detail.empty()
                ? "intent is ambiguous; no operation was prepared"
                : interpretation.detail;
            outcome.clarification_questions = interpretation.clarification_questions;
            event.event_type = "intent.clarification_required";
            event.outcome = "needs_clarification";
            event.detail = "clarification_count="
                + std::to_string(outcome.clarification_questions.size());
        }
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    if (interpretation.status == IntentInterpretationStatus::Unsupported)
    {
        outcome.status = NativeInteractionStatus::Unsupported;
        outcome.detail = interpretation.detail.empty()
            ? "objective is not supported by the available Sovereign operation contracts"
            : interpretation.detail;
        event.event_type = "intent.unsupported";
        event.outcome = "unsupported";
        event.detail = "interpreter declined the objective; no capability or governance request was made";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    if (interpretation.status != IntentInterpretationStatus::Complete)
    {
        outcome.status = NativeInteractionStatus::InterpretationUnavailable;
        outcome.detail = interpretation.detail.empty()
            ? "intent interpreter could not produce a complete typed interpretation"
            : interpretation.detail;
        event.event_type = "intent.interpretation_failed";
        event.outcome = "unavailable";
        event.detail = "typed intent interpretation was unavailable";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    if (!MatchesRequest(interpretation.plan, request))
    {
        outcome.status = NativeInteractionStatus::InvalidIntent;
        outcome.detail = "interpreter changed requester, objective, constraints, or declared scope";
        event.event_type = "intent.interpretation_rejected";
        event.outcome = "request_contract_mismatch";
        event.detail = "typed interpretation did not preserve the original request contract";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    auto intent_plan = std::move(interpretation.plan);
    intent_plan.intent.id = outcome.interaction_id;
    intent_plan.intent.created_unix_seconds = NowUnixSeconds();
    const auto validation = ValidateIntentPlan(intent_plan);
    if (!validation.Ok())
    {
        outcome.status = NativeInteractionStatus::InvalidIntent;
        outcome.detail = validation.detail.empty()
            ? "typed intent plan failed validation"
            : validation.detail;
        event.event_type = "intent.validation_failed";
        event.outcome = "invalid";
        event.detail = "typed intent plan failed structural validation";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    outcome.intent_plan_sha256 = ComputeIntentPlanSha256(intent_plan);
    if (outcome.intent_plan_sha256.empty())
    {
        outcome.status = NativeInteractionStatus::InvalidIntent;
        outcome.detail = "typed intent plan digest could not be computed";
        event.event_type = "intent.digest_failed";
        event.outcome = "integrity_failure";
        event.detail = "intent plan digest computation failed";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    outcome.assumptions = intent_plan.intent.assumptions;
    outcome.assumptions.insert(
        outcome.assumptions.end(),
        intent_plan.assumptions.begin(),
        intent_plan.assumptions.end());

    event.event_type = "intent.interpreted";
    event.outcome = "complete";
    event.intent_plan_sha256 = outcome.intent_plan_sha256;
    event.detail = "typed_requirements=" + std::to_string(intent_plan.requirements.size())
        + ";assumptions=" + std::to_string(outcome.assumptions.size());
    event.occurred_unix_seconds = NowUnixSeconds();
    if (!AppendAudit(event))
    {
        outcome.status = NativeInteractionStatus::AuditIncomplete;
        outcome.detail = "intent was interpreted but the audit record was not persisted";
        outcome.audit_recorded = false;
        return outcome;
    }

    IntentCapabilityAssessment assessment;
    try
    {
        assessment = AssessIntentCapabilities(intent_plan, discovery_, authorization_);
    }
    catch (...)
    {
        outcome.status = NativeInteractionStatus::CapabilityBlocked;
        outcome.detail = "capability discovery or authorization provider failed";
        event.event_type = "capabilities.assessment_failed";
        event.outcome = "provider_unavailable";
        event.detail = "capability provider raised an exception";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }
    outcome.capability_assessments = assessment.Assessments();
    if (!assessment.Authorized() || !assessment.Matches(intent_plan))
    {
        outcome.status = NativeInteractionStatus::CapabilityBlocked;
        outcome.detail = AssessmentSummary(assessment);
        const bool provider_unavailable = std::any_of(
            assessment.Assessments().begin(), assessment.Assessments().end(),
            [](const CapabilityRequirementAssessment& requirement) {
                return requirement.candidates.empty();
            });
        event.event_type = "capabilities.blocked";
        event.outcome = provider_unavailable ? "provider_unavailable" : "not_authorized";
        event.detail = outcome.detail;
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    event.event_type = "capabilities.assessed";
    event.outcome = "authorized";
    event.detail = "authorized_requirements="
        + std::to_string(outcome.capability_assessments.size());
    event.occurred_unix_seconds = NowUnixSeconds();
    if (!AppendAudit(event))
    {
        outcome.status = NativeInteractionStatus::AuditIncomplete;
        outcome.detail = "capabilities were assessed but the audit record was not persisted";
        outcome.audit_recorded = false;
        return outcome;
    }

    auto execution_plan = BuildExecutionPlan(intent_plan);
    if (!execution_plan.Ok())
    {
        outcome.status = NativeInteractionStatus::InvalidIntent;
        outcome.cognitive_error = execution_plan.error;
        outcome.detail = "typed requirements could not be ordered into a valid execution plan";
        event.event_type = "execution_plan.rejected";
        event.outcome = "invalid_dependency_order";
        event.detail = "typed requirements could not be topologically ordered";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    Result<ExecutionSequence> sequence;
    try
    {
        sequence = cognitive_.BuildExecutionSequence(
            execution_plan.value, intent_plan, assessment);
    }
    catch (...)
    {
        outcome.status = NativeInteractionStatus::GovernanceBlocked;
        outcome.cognitive_error = CognitiveError::ExecutionUnavailable;
        outcome.detail = "execution sequence construction raised an exception";
        event.event_type = "execution_sequence.rejected";
        event.outcome = "sequence_construction_exception";
        event.detail = "cognitive sequence builder raised an exception";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        else
        {
            outcome.audit_recorded = true;
        }
        return outcome;
    }
    if (!sequence.Ok())
    {
        outcome.status = NativeInteractionStatus::GovernanceBlocked;
        outcome.cognitive_error = sequence.error;
        outcome.detail = "execution sequence could not be constructed: "
            + CognitiveErrorName(sequence.error);
        event.event_type = "execution_sequence.rejected";
        event.outcome = "sequence_construction_failed";
        event.detail = CognitiveErrorName(sequence.error);
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    sovereign::governance::DecisionId decision_id{};
    decision_id.bytes = sequence.value.decision_id;
    auto decision = cognitive_.GetGovernanceDecision(decision_id);
    if (!decision.Ok()
        || decision.value.requester.bytes != request.requester.bytes
        || decision.value.action != "execute-plan"
        || decision.value.summary != "Execute typed intent plan: " + sequence.value.plan_sha256
        || decision.value.evidence_ref != "plan://" + sequence.value.plan_sha256)
    {
        outcome.status = NativeInteractionStatus::GovernanceBlocked;
        outcome.detail = "sequence governance decision is missing or does not match the prepared plan";
        event.event_type = "governance.binding_rejected";
        event.outcome = "decision_mismatch";
        event.execution_plan_sha256 = sequence.value.plan_sha256;
        event.decision_ref = DecisionRef(decision_id);
        event.detail = "governance decision did not bind to the exact requester and execution plan";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.audit_recorded = false;
        }
        return outcome;
    }

    PreparedInteraction prepared;
    prepared.interaction_id_ = outcome.interaction_id;
    prepared.intent_plan_ = std::move(intent_plan);
    prepared.capability_assessment_ = std::move(assessment);
    prepared.sequence_ = std::move(sequence.value);
    prepared.intent_plan_sha256_ = outcome.intent_plan_sha256;
    prepared.execution_plan_sha256_ = prepared.sequence_.plan_sha256;
    prepared.decision_id_ = decision_id;

    outcome.execution_plan_sha256 = prepared.execution_plan_sha256_;
    outcome.decision_id = decision_id;

    if (decision.value.status == sovereign::governance::DecisionStatus::Pending)
    {
        outcome.status = NativeInteractionStatus::AwaitingOwnerApproval;
        outcome.detail = "typed operation sequence is prepared and awaits Owner approval";
    }
    else if (OwnerApproved(decision.value))
    {
        outcome.status = NativeInteractionStatus::ReadyForExecution;
        outcome.detail = "Owner approval is recorded; execution still requires an explicit ExecuteApproved call";
    }
    else if (decision.value.status == sovereign::governance::DecisionStatus::Rejected)
    {
        outcome.status = NativeInteractionStatus::ApprovalRejected;
        outcome.detail = "Owner rejected the prepared operation sequence";
    }
    else if (decision.value.status == sovereign::governance::DecisionStatus::Cancelled)
    {
        outcome.status = NativeInteractionStatus::ApprovalCancelled;
        outcome.detail = "the prepared operation sequence was cancelled";
    }
    else
    {
        outcome.status = NativeInteractionStatus::GovernanceBlocked;
        outcome.detail = "governance decision is not an explicit, current Owner approval";
    }

    event.event_type = "governance.requested";
    event.outcome = outcome.status == NativeInteractionStatus::AwaitingOwnerApproval
        ? "pending_owner_approval"
        : (outcome.status == NativeInteractionStatus::ReadyForExecution
            ? "owner_approved"
            : (outcome.status == NativeInteractionStatus::ApprovalRejected
                ? "owner_rejected"
                : (outcome.status == NativeInteractionStatus::ApprovalCancelled
                    ? "cancelled" : "blocked")));
    event.intent_plan_sha256 = outcome.intent_plan_sha256;
    event.execution_plan_sha256 = outcome.execution_plan_sha256;
    event.decision_ref = DecisionRef(decision_id);
    event.detail = "execution sequence prepared; no dispatch occurred";
    event.occurred_unix_seconds = NowUnixSeconds();
    if (!AppendAudit(event))
    {
        outcome.status = NativeInteractionStatus::AuditIncomplete;
        outcome.detail = "governance decision exists but its audit record was not persisted";
        outcome.audit_recorded = false;
        outcome.prepared = std::move(prepared);
        return outcome;
    }

    prepared.audit_ready_ = true;
    outcome.prepared = std::move(prepared);
    outcome.audit_recorded = true;
    return outcome;
}

NativeInteractionOutcome NativeInteractionEngine::ExecuteApproved(
    const PreparedInteraction& prepared,
    const StepExecutor& executor,
    const StepVerifier& verifier,
    ExecutionReplayLedger& replay_ledger)
{
    NativeInteractionOutcome outcome;
    outcome.interaction_id = prepared.InteractionId();
    outcome.intent_plan_sha256 = prepared.IntentPlanSha256();
    outcome.execution_plan_sha256 = prepared.ExecutionPlanSha256();
    outcome.decision_id = prepared.Decision();
    outcome.assumptions = prepared.Intent().intent.assumptions;
    outcome.assumptions.insert(
        outcome.assumptions.end(),
        prepared.Intent().assumptions.begin(),
        prepared.Intent().assumptions.end());

    const auto record_blocked = [&](const std::string& event_type,
                                    const std::string& event_outcome,
                                    const std::string& detail) {
        InteractionAuditEvent event;
        event.interaction_id = prepared.InteractionId();
        event.actor = prepared.Intent().intent.requester;
        event.event_type = event_type;
        event.outcome = event_outcome;
        event.intent_plan_sha256 = prepared.IntentPlanSha256();
        event.execution_plan_sha256 = prepared.ExecutionPlanSha256();
        event.decision_ref = DecisionRef(prepared.Decision());
        event.detail = detail;
        event.occurred_unix_seconds = NowUnixSeconds();
        const bool recorded = AppendAudit(event);
        outcome.audit_recorded = recorded;
        if (!recorded)
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.detail += "; blocked-attempt audit record was not persisted";
        }
    };

    if (!prepared.AuditReady())
    {
        outcome.status = NativeInteractionStatus::AuditUnavailable;
        outcome.detail = "prepared interaction is not audit-ready";
        record_blocked("execution.blocked", "preparation_not_audit_ready", outcome.detail);
        return outcome;
    }

    if (!prepared.CapabilityAssessment().Authorized()
        || !prepared.CapabilityAssessment().Matches(prepared.Intent())
        || prepared.IntentPlanSha256() != ComputeIntentPlanSha256(prepared.Intent())
        || prepared.ExecutionPlanSha256() != prepared.Sequence().plan_sha256
        || prepared.Decision().bytes != prepared.Sequence().decision_id)
    {
        outcome.status = NativeInteractionStatus::InvalidIntent;
        outcome.detail = "prepared interaction integrity or capability binding check failed";
        record_blocked("execution.blocked", "prepared_integrity_failure", outcome.detail);
        return outcome;
    }

    auto decision = cognitive_.GetGovernanceDecision(prepared.Decision());
    if (!decision.Ok()
        || decision.value.requester.bytes != prepared.Intent().intent.requester.bytes
        || decision.value.action != "execute-plan"
        || decision.value.summary != "Execute typed intent plan: " + prepared.ExecutionPlanSha256()
        || decision.value.evidence_ref != "plan://" + prepared.ExecutionPlanSha256())
    {
        outcome.status = NativeInteractionStatus::GovernanceBlocked;
        outcome.detail = "governance decision no longer matches the prepared interaction";
        record_blocked("governance.execution_blocked", "decision_mismatch", outcome.detail);
        return outcome;
    }

    if (decision.value.status == sovereign::governance::DecisionStatus::Pending)
    {
        outcome.status = NativeInteractionStatus::AwaitingOwnerApproval;
        outcome.detail = "Owner approval is still pending";
        record_blocked("governance.execution_blocked", "pending_owner_approval", outcome.detail);
        return outcome;
    }
    if (decision.value.status == sovereign::governance::DecisionStatus::Rejected)
    {
        outcome.status = NativeInteractionStatus::ApprovalRejected;
        outcome.detail = "Owner rejected the prepared operation sequence";
        record_blocked("governance.execution_blocked", "owner_rejected", outcome.detail);
        return outcome;
    }
    if (decision.value.status == sovereign::governance::DecisionStatus::Cancelled)
    {
        outcome.status = NativeInteractionStatus::ApprovalCancelled;
        outcome.detail = "the prepared operation sequence was cancelled";
        record_blocked("governance.execution_blocked", "cancelled", outcome.detail);
        return outcome;
    }
    if (!OwnerApproved(decision.value))
    {
        outcome.status = NativeInteractionStatus::GovernanceBlocked;
        outcome.detail = "execution requires a current, explicit Owner approval";
        record_blocked("governance.execution_blocked", "not_owner_approved", outcome.detail);
        return outcome;
    }

    InteractionAuditEvent event;
    event.interaction_id = prepared.InteractionId();
    event.actor = prepared.Intent().intent.requester;
    event.event_type = "execution.dispatch_requested";
    event.outcome = "owner_approved";
    event.intent_plan_sha256 = prepared.IntentPlanSha256();
    event.execution_plan_sha256 = prepared.ExecutionPlanSha256();
    event.decision_ref = DecisionRef(prepared.Decision());
    event.detail = "dispatch requested after Owner approval and capability revalidation contract checks";
    event.occurred_unix_seconds = NowUnixSeconds();
    if (!AppendAudit(event))
    {
        outcome.status = NativeInteractionStatus::AuditUnavailable;
        outcome.detail = "pre-dispatch audit record was not persisted; no operation was dispatched";
        return outcome;
    }

    outcome.audit_recorded = true;
    Result<ExecutionSequence> execution;
    try
    {
        execution = cognitive_.ExecuteApprovedSequence(
            prepared.Sequence(), prepared.Decision(), executor, &verifier,
            &authorization_, replay_ledger);
    }
    catch (...)
    {
        outcome.status = NativeInteractionStatus::ExecutionIndeterminate;
        outcome.detail = "execution invocation raised an exception; side-effect outcome may be indeterminate";
        event.event_type = "execution.indeterminate";
        event.outcome = "unknown_side_effect_state";
        event.detail = "execution boundary raised an exception after dispatch invocation began";
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.detail += "; indeterminate execution audit record was not persisted";
            outcome.audit_recorded = false;
        }
        else
        {
            outcome.audit_recorded = true;
        }
        return outcome;
    }
    if (!execution.Ok())
    {
        outcome.cognitive_error = execution.error;
        outcome.status = execution.error == CognitiveError::ReplayDetected
            ? NativeInteractionStatus::ReplayBlocked
            : (execution.error == CognitiveError::ExecutionIndeterminate
                ? NativeInteractionStatus::ExecutionIndeterminate
                : NativeInteractionStatus::ExecutionFailed);
        outcome.detail = outcome.status == NativeInteractionStatus::ExecutionIndeterminate
            ? "executor raised after dispatch began; side-effect outcome may be indeterminate"
            : "execution did not complete: " + CognitiveErrorName(execution.error);
        if (!execution.value.steps.empty())
            outcome.execution = execution.value;

        event.event_type = outcome.status == NativeInteractionStatus::ExecutionIndeterminate
            ? "execution.indeterminate" : "execution.failed";
        event.outcome = outcome.status == NativeInteractionStatus::ReplayBlocked
            ? "replay_blocked"
            : (outcome.status == NativeInteractionStatus::ExecutionIndeterminate
                ? "unknown_side_effect_state" : "failed");
        event.detail = "execution_error=" + CognitiveErrorName(execution.error);
        event.occurred_unix_seconds = NowUnixSeconds();
        if (!AppendAudit(event))
        {
            outcome.status = NativeInteractionStatus::AuditIncomplete;
            outcome.detail += "; failure audit record was not persisted";
            outcome.audit_recorded = false;
        }
        else
        {
            outcome.audit_recorded = true;
        }
        return outcome;
    }

    outcome.execution = execution.value;
    outcome.status = execution.value.status == ExecutionStatus::Completed
        ? NativeInteractionStatus::Completed
        : (execution.value.status == ExecutionStatus::Indeterminate
            ? NativeInteractionStatus::ExecutionIndeterminate
            : NativeInteractionStatus::ExecutionFailed);
    outcome.detail = outcome.status == NativeInteractionStatus::Completed
        ? "sequence completed and every dispatched step passed independent verification"
        : "execution sequence did not reach the Completed state";

    event.event_type = outcome.status == NativeInteractionStatus::Completed
        ? "execution.completed"
        : (outcome.status == NativeInteractionStatus::ExecutionIndeterminate
            ? "execution.indeterminate" : "execution.failed");
    event.outcome = outcome.status == NativeInteractionStatus::Completed
        ? "verified"
        : (outcome.status == NativeInteractionStatus::ExecutionIndeterminate
            ? "unknown_side_effect_state" : "incomplete");
    event.evidence_refs = EvidenceRefs(execution.value);
    event.detail = "verified_steps=" + std::to_string(event.evidence_refs.size())
        + ";sequence_status=" + std::to_string(static_cast<unsigned>(execution.value.status));
    event.occurred_unix_seconds = NowUnixSeconds();
    if (!AppendAudit(event))
    {
        outcome.status = NativeInteractionStatus::AuditIncomplete;
        outcome.detail += "; execution result exists but final audit record was not persisted";
        outcome.audit_recorded = false;
    }
    else
    {
        outcome.audit_recorded = true;
    }
    return outcome;
}

std::uint64_t NativeInteractionEngine::NowUnixSeconds()
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

bool NativeInteractionEngine::AppendAudit(const InteractionAuditEvent& event) const noexcept
{
    try
    {
        return audit_.Append(event);
    }
    catch (...)
    {
        return false;
    }
}

} // namespace sovereign::cognitive
