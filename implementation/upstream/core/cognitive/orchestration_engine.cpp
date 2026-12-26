#include "orchestration_engine.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <openssl/evp.h>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace sovereign::cognitive
{

namespace
{
void AppendField(std::string& canonical, std::string_view value)
{
    canonical += std::to_string(value.size());
    canonical.push_back(':');
    canonical.append(value);
    canonical.push_back('|');
}

void AppendDoubleField(std::string& canonical, double value)
{
    std::ostringstream encoded;
    encoded << std::hexfloat << value;
    AppendField(canonical, encoded.str());
}

std::string PlanDigest(const ExecutionSequence& sequence)
{
    std::string canonical = "sovereign.execution-sequence.v3|";
    AppendField(canonical, std::string_view(
        reinterpret_cast<const char*>(sequence.id.bytes.data()),
        sequence.id.bytes.size()));
    AppendField(canonical, std::string_view(
        reinterpret_cast<const char*>(sequence.requester.bytes.data()),
        sequence.requester.bytes.size()));
    AppendField(canonical, sequence.goal);
    AppendField(canonical, std::to_string(sequence.created_unix_seconds));
    AppendField(canonical, sequence.intent_plan_sha256);
    AppendField(canonical, std::to_string(sequence.operation_requirements.size()));
    for (const auto& requirement : sequence.operation_requirements)
    {
        AppendField(canonical, requirement.requirement_id);
        AppendField(canonical, requirement.capability_id);
        AppendField(canonical, requirement.operation_id);
        AppendField(canonical, requirement.workspace_scope);
        AppendField(canonical, std::to_string(static_cast<unsigned>(requirement.risk)));
        AppendField(canonical, requirement.reversible ? "1" : "0");
        AppendDoubleField(canonical, requirement.uncertainty);
        AppendField(canonical, std::to_string(requirement.resource_scopes.size()));
        for (const auto& scope : requirement.resource_scopes)
        {
            AppendField(canonical, scope.resource_type);
            AppendField(canonical, scope.resource_id);
            AppendField(canonical, scope.access_scope);
        }
        AppendField(canonical, std::to_string(requirement.dependency_ids.size()));
        for (const auto& dependency : requirement.dependency_ids)
            AppendField(canonical, dependency);
    }
    AppendField(canonical, std::to_string(sequence.capability_bindings.size()));
    for (const auto& binding : sequence.capability_bindings)
    {
        AppendField(canonical, binding.requirement_id);
        AppendField(canonical, binding.candidate_id);
        AppendField(canonical, binding.provider_id);
        AppendField(canonical, binding.capability_id);
        AppendField(canonical, binding.operation_id);
        AppendField(canonical, binding.workspace_scope);
        AppendField(canonical, std::to_string(static_cast<unsigned>(binding.candidate_availability)));
        AppendField(canonical, binding.provenance);
        AppendField(canonical, binding.constraints);
        AppendField(canonical, binding.authorization_decision_ref);
        AppendField(canonical, binding.authorization_policy_version);
        AppendField(canonical, binding.provider_trust_ref);
        AppendField(canonical, std::to_string(binding.authorization_expires_unix_seconds));
        AppendField(canonical, std::to_string(binding.resource_scopes.size()));
        for (const auto& scope : binding.resource_scopes)
        {
            AppendField(canonical, scope.resource_type);
            AppendField(canonical, scope.resource_id);
            AppendField(canonical, scope.access_scope);
        }
        AppendField(canonical, std::to_string(binding.evidence_refs.size()));
        for (const auto& evidence : binding.evidence_refs)
            AppendField(canonical, evidence);
    }
    AppendField(canonical, std::to_string(sequence.steps.size()));
    for (const auto& step : sequence.steps)
    {
        AppendField(canonical, step.action);
        AppendField(canonical, step.detail);
        AppendField(canonical, step.requires_governance ? "1" : "0");
        AppendField(canonical, step.has_operation_requirement ? "1" : "0");
        if (step.has_operation_requirement)
        {
            const auto& requirement = step.operation_requirement;
            AppendField(canonical, requirement.requirement_id);
            AppendField(canonical, requirement.capability_id);
            AppendField(canonical, requirement.operation_id);
            AppendField(canonical, requirement.workspace_scope);
            AppendField(canonical, std::to_string(static_cast<unsigned>(requirement.risk)));
            AppendField(canonical, requirement.reversible ? "1" : "0");
            AppendDoubleField(canonical, requirement.uncertainty);
            AppendField(canonical, std::to_string(requirement.resource_scopes.size()));
            for (const auto& scope : requirement.resource_scopes)
            {
                AppendField(canonical, scope.resource_type);
                AppendField(canonical, scope.resource_id);
                AppendField(canonical, scope.access_scope);
            }
            AppendField(canonical, std::to_string(requirement.dependency_ids.size()));
            for (const auto& dependency : requirement.dependency_ids)
                AppendField(canonical, dependency);
            AppendField(canonical, step.candidate_id);
            AppendField(canonical, step.provider_id);
            AppendField(canonical, step.authorization_decision_ref);
        }
    }

    std::array<unsigned char, 32> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(canonical.data(), canonical.size(), digest.data(),
            &digest_size, EVP_sha256(), nullptr) != 1 || digest_size != digest.size())
        return {};

    std::ostringstream encoded;
    encoded << "sha256:" << std::hex << std::setfill('0');
    for (const auto byte : digest)
        encoded << std::setw(2) << static_cast<unsigned int>(byte);
    return encoded.str();
}

bool SamePrincipal(
    const sovereign::governance::PrincipalId& a,
    const PrincipalId& b) noexcept
{
    return a.bytes == b.bytes;
}
} // namespace

std::string ComputeExecutionSequenceSha256(const ExecutionSequence& sequence)
{
    return PlanDigest(sequence);
}

Result<AnalysisId> OrchestrationEngine::NewId() const
{
    return GenerateAnalysisId(random_bytes_provider_);
}

std::uint64_t OrchestrationEngine::NowUnixSeconds()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

OrchestrationEngine::OrchestrationEngine(
    sovereign::governance::GovernanceService* governance,
    sovereign::memory::MemoryEngine* memory,
    common::SecureRandomBytesProvider provider)
    : governance_(governance)
    , memory_(memory)
    , random_bytes_provider_(provider)
{
}

Result<ExecutionSequence> OrchestrationEngine::BuildSequence(const ExecutionPlan& plan)
{
    return BuildSequenceInternal(plan, nullptr, nullptr);
}

Result<ExecutionSequence> OrchestrationEngine::BuildSequence(
    const ExecutionPlan& plan,
    const IntentPlan& intent_plan,
    const IntentCapabilityAssessment& capability_assessment)
{
    return BuildSequenceInternal(plan, &intent_plan, &capability_assessment);
}

Result<ExecutionSequence> OrchestrationEngine::BuildSequenceInternal(
    const ExecutionPlan& plan,
    const IntentPlan* intent_plan,
    const IntentCapabilityAssessment* capability_assessment)
{
    Result<ExecutionSequence> result;
    if (plan.goal.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    auto generated_id = NewId();
    if (!generated_id.Ok())
    {
        result.error = generated_id.error;
        return result;
    }
    if (governance_ == nullptr)
    {
        result.error = CognitiveError::GovernanceRequired;
        return result;
    }
    if (plan.steps.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }
    if (intent_plan != nullptr)
    {
        const auto validation = ValidateIntentPlan(*intent_plan);
        if (!validation.Ok() ||
            intent_plan->intent.requester.bytes != plan.requester.bytes ||
            intent_plan->intent.objective != plan.goal ||
            capability_assessment == nullptr ||
            !capability_assessment->Authorized() ||
            !capability_assessment->Matches(*intent_plan))
        {
            result.error = CognitiveError::Unauthorized;
            return result;
        }
        const auto bindings = capability_assessment->Bindings();
        if (bindings.size() != intent_plan->requirements.size())
        {
            result.error = CognitiveError::Unauthorized;
            return result;
        }
        for (std::size_t index = 0; index < bindings.size(); ++index)
        {
            const auto& requirement = intent_plan->requirements[index];
            const auto& binding = bindings[index];
            if (binding.requirement_id != requirement.requirement_id ||
                binding.capability_id != requirement.capability_id ||
                binding.operation_id != requirement.operation_id ||
                binding.workspace_scope != requirement.workspace_scope ||
                binding.resource_scopes != requirement.resource_scopes)
            {
                result.error = CognitiveError::IntegrityFailure;
                return result;
            }
        }
    }

    ExecutionSequence seq;
    seq.id = generated_id.value;
    seq.requester = plan.requester;
    seq.goal = plan.goal;
    seq.created_unix_seconds = NowUnixSeconds();
    seq.status = ExecutionStatus::Queued;
    if (intent_plan != nullptr)
    {
        seq.intent_plan_sha256 = capability_assessment->IntentPlanSha256();
        if (seq.intent_plan_sha256.empty())
        {
            result.error = CognitiveError::IntegrityFailure;
            return result;
        }
        seq.operation_requirements = intent_plan->requirements;
        seq.capability_bindings = capability_assessment->Bindings();
    }

    std::unordered_map<std::string, const OperationRequirement*> typed_requirements;
    std::unordered_map<std::string, CapabilityBinding> typed_bindings;
    if (intent_plan != nullptr)
    {
        for (const auto& requirement : intent_plan->requirements)
            typed_requirements.emplace(requirement.requirement_id, &requirement);
        const auto bindings = capability_assessment->Bindings();
        for (const auto& binding : bindings)
            typed_bindings.emplace(binding.requirement_id, binding);
    }

    std::unordered_set<std::string> mapped_requirements;
    for (const auto& step : plan.steps)
    {
        if (step.action.empty() || step.detail.empty())
        {
            result.error = CognitiveError::InvalidArgument;
            return result;
        }
        OrchestrationStep item;
        item.action = step.action;
        item.detail = step.detail;
        item.requires_governance = step.requires_governance;
        item.status = ExecutionStatus::Queued;

        if (intent_plan != nullptr)
        {
            const auto requirement_it = typed_requirements.find(step.requirement_id);
            const auto binding_it = typed_bindings.find(step.requirement_id);
            if (step.requirement_id.empty() ||
                requirement_it == typed_requirements.end() ||
                binding_it == typed_bindings.end() ||
                !mapped_requirements.insert(step.requirement_id).second)
            {
                result.error = CognitiveError::InvalidArgument;
                return result;
            }

            const auto& requirement = *requirement_it->second;
            const auto& binding = binding_it->second;
            if (step.capability_id != requirement.capability_id ||
                step.operation_id != requirement.operation_id ||
                step.workspace_scope != requirement.workspace_scope ||
                binding.capability_id != requirement.capability_id ||
                binding.operation_id != requirement.operation_id ||
                binding.workspace_scope != requirement.workspace_scope)
            {
                result.error = CognitiveError::Unauthorized;
                return result;
            }

            for (const auto& dependency : requirement.dependency_ids)
            {
                if (mapped_requirements.find(dependency) == mapped_requirements.end())
                {
                    result.error = CognitiveError::InvalidArgument;
                    return result;
                }
            }

            item.has_operation_requirement = true;
            item.operation_requirement = requirement;
            item.candidate_id = binding.candidate_id;
            item.provider_id = binding.provider_id;
            item.authorization_decision_ref = binding.authorization_decision_ref;
        }
        else if (!step.requirement_id.empty() ||
            !step.capability_id.empty() ||
            !step.operation_id.empty() ||
            !step.workspace_scope.empty())
        {
            result.error = CognitiveError::InvalidArgument;
            return result;
        }

        seq.steps.push_back(std::move(item));
    }

    if (intent_plan != nullptr &&
        mapped_requirements.size() != intent_plan->requirements.size())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    seq.plan_sha256 = PlanDigest(seq);
    if (seq.plan_sha256.empty())
    {
        result.error = CognitiveError::IntegrityFailure;
        return result;
    }

    const std::string governance_summary = intent_plan == nullptr
        ? "Sequence execution for: " + plan.goal
        : "Execute typed intent plan: " + seq.plan_sha256;
    const auto allowed = governance_->RequestDecision(
        sovereign::governance::PrincipalId{plan.requester.bytes},
        "execute-plan",
        governance_summary,
        "plan://" + seq.plan_sha256);
    if (!allowed.Ok())
    {
        result.error = CognitiveError::GovernanceRequired;
        return result;
    }
    seq.decision_id = allowed.value.bytes;

    if (memory_ != nullptr && intent_plan == nullptr)
    {
        sovereign::memory::MemoryRecord rec;
        rec.author = plan.requester;
        rec.tags = {"cognitive", "orchestration", "plan"};
        rec.body = "goal:" + seq.goal + "|plan_sha256=" + seq.plan_sha256;
        rec.importance = 0.7;
        rec.created_unix_seconds = seq.created_unix_seconds;
        static_cast<void>(memory_->Append(rec));
    }

    result.value = seq;
    return result;
}

Result<ExecutionSequence> OrchestrationEngine::ExecuteApprovedPlan(
    const ExecutionSequence& sequence,
    const sovereign::governance::DecisionId& decision_id,
    const StepExecutor& executor,
    const StepVerifier* verifier,
    ExecutionReplayLedger& replay_ledger)
{
    return ExecuteApprovedPlan(sequence, decision_id, executor, verifier, nullptr, replay_ledger);
}

Result<ExecutionSequence> OrchestrationEngine::ExecuteApprovedPlan(
    const ExecutionSequence& sequence,
    const sovereign::governance::DecisionId& decision_id,
    const StepExecutor& executor,
    const StepVerifier* verifier,
    const CapabilityAuthorizationProvider* authorization_provider,
    ExecutionReplayLedger& replay_ledger)
{
    Result<ExecutionSequence> result;
    if (sequence.steps.empty() || sequence.goal.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }
    if (sequence.status != ExecutionStatus::Queued)
    {
        result.error = CognitiveError::NotApproved;
        return result;
    }
    if (governance_ == nullptr)
    {
        result.error = CognitiveError::GovernanceRequired;
        return result;
    }
    if (!executor || verifier == nullptr)
    {
        result.error = CognitiveError::ExecutionUnavailable;
        return result;
    }
    if (sequence.plan_sha256.empty() ||
        sequence.plan_sha256 != PlanDigest(sequence))
    {
        result.error = CognitiveError::IntegrityFailure;
        return result;
    }
    for (const auto& step : sequence.steps)
    {
        if (step.status != ExecutionStatus::Queued ||
            !step.evidence_ref.empty() ||
            !step.verification_detail.empty())
        {
            result.error = CognitiveError::IntegrityFailure;
            return result;
        }
    }
    const bool has_typed_steps = std::any_of(
        sequence.steps.begin(), sequence.steps.end(),
        [](const OrchestrationStep& step) { return step.has_operation_requirement; });
    if (has_typed_steps && authorization_provider == nullptr)
    {
        result.error = CognitiveError::ExecutionUnavailable;
        return result;
    }
    const bool all_steps_typed = std::all_of(
        sequence.steps.begin(), sequence.steps.end(),
        [](const OrchestrationStep& step) { return step.has_operation_requirement; });
    if ((has_typed_steps && (!all_steps_typed || sequence.intent_plan_sha256.empty() ||
            sequence.operation_requirements.size() != sequence.steps.size() ||
            sequence.capability_bindings.size() != sequence.operation_requirements.size())) ||
        (!has_typed_steps && (!sequence.intent_plan_sha256.empty() ||
            !sequence.operation_requirements.empty() || !sequence.capability_bindings.empty())))
    {
        result.error = CognitiveError::IntegrityFailure;
        return result;
    }
    if (decision_id.bytes != sequence.decision_id)
    {
        result.error = CognitiveError::NotApproved;
        return result;
    }

    const auto got = governance_->Get(decision_id);
    if (!got.Ok())
    {
        result.error = CognitiveError::GovernanceRequired;
        return result;
    }
    if (got.value.status != sovereign::governance::DecisionStatus::Approved ||
        got.value.action != "execute-plan" ||
        got.value.summary != (sequence.intent_plan_sha256.empty()
            ? "Sequence execution for: " + sequence.goal
            : "Execute typed intent plan: " + sequence.plan_sha256) ||
        got.value.evidence_ref != "plan://" + sequence.plan_sha256 ||
        !SamePrincipal(got.value.requester, sequence.requester))
    {
        result.error = CognitiveError::NotApproved;
        return result;
    }

    const ExecutionLedgerKey ledger_key{sequence.plan_sha256, sequence.decision_id};
    const auto claim = replay_ledger.Claim(ledger_key, sequence.steps.size());
    if (claim == ExecutionLedgerError::AlreadyClaimed)
    {
        result.error = CognitiveError::ReplayDetected;
        return result;
    }
    if (claim != ExecutionLedgerError::Ok)
    {
        result.error = CognitiveError::PersistenceFailure;
        return result;
    }

    ExecutionSequence executed = sequence;
    executed.status = ExecutionStatus::InProgress;
    for (std::size_t step_index = 0; step_index < executed.steps.size(); ++step_index)
    {
        auto& step = executed.steps[step_index];
        const auto fail_before_dispatch = [&](const std::string& detail, CognitiveError error) {
            step.status = ExecutionStatus::Failed;
            step.verification_detail = detail;
            executed.status = ExecutionStatus::Failed;
            const auto ledger_failure = replay_ledger.Fail(ledger_key, detail);
            result.error = ledger_failure == ExecutionLedgerError::Ok
                ? error
                : CognitiveError::PersistenceFailure;
            result.value = std::move(executed);
        };
        std::uint64_t dispatch_authorization_expires_unix_seconds = 0;

        if (step.has_operation_requirement)
        {
            const auto binding_it = std::find_if(
                sequence.capability_bindings.begin(), sequence.capability_bindings.end(),
                [&](const CapabilityBinding& binding) {
                    return binding.requirement_id == step.operation_requirement.requirement_id;
                });
            if (binding_it == sequence.capability_bindings.end())
            {
                fail_before_dispatch("capability_binding_missing", CognitiveError::IntegrityFailure);
                return result;
            }

            const auto& binding = *binding_it;
            const auto& requirement = step.operation_requirement;
            if (binding.candidate_id != step.candidate_id ||
                binding.provider_id != step.provider_id ||
                binding.authorization_decision_ref != step.authorization_decision_ref ||
                binding.capability_id != requirement.capability_id ||
                binding.operation_id != requirement.operation_id ||
                binding.workspace_scope != requirement.workspace_scope ||
                binding.candidate_availability != CapabilityAvailability::Available ||
                binding.resource_scopes != requirement.resource_scopes ||
                binding.authorization_decision_ref.empty() ||
                binding.authorization_policy_version.empty() ||
                binding.provider_trust_ref.empty() ||
                binding.authorization_expires_unix_seconds == 0)
            {
                fail_before_dispatch("capability_binding_integrity_mismatch", CognitiveError::IntegrityFailure);
                return result;
            }

            if (NowUnixSeconds() >= binding.authorization_expires_unix_seconds)
            {
                fail_before_dispatch("capability_authorization_expired",
                    CognitiveError::AuthorizationRevalidationFailed);
                return result;
            }

            CapabilityCandidate candidate;
            candidate.candidate_id = binding.candidate_id;
            candidate.provider_id = binding.provider_id;
            candidate.capability_id = binding.capability_id;
            candidate.operation_id = binding.operation_id;
            candidate.workspace_scope = binding.workspace_scope;
            candidate.resource_scopes = binding.resource_scopes;
            candidate.availability = binding.candidate_availability;
            candidate.provenance = binding.provenance;
            candidate.evidence_refs = binding.evidence_refs;
            candidate.constraints = binding.constraints;

            CapabilityAuthorizationResult revalidation;
            try
            {
                revalidation = authorization_provider->Revalidate(
                    sequence.requester, sequence.intent_plan_sha256, requirement, candidate,
                    binding.authorization_decision_ref, binding.authorization_policy_version,
                    binding.provider_trust_ref, binding.authorization_expires_unix_seconds);
            }
            catch (...)
            {
                revalidation.status = CapabilityAuthorizationStatus::Unavailable;
            }

            if (revalidation.status != CapabilityAuthorizationStatus::Permitted ||
                revalidation.decision_ref != binding.authorization_decision_ref ||
                revalidation.policy_version != binding.authorization_policy_version ||
                revalidation.provider_trust_ref != binding.provider_trust_ref ||
                revalidation.expires_unix_seconds != binding.authorization_expires_unix_seconds)
            {
                fail_before_dispatch("capability_authorization_revalidation_failed",
                    CognitiveError::AuthorizationRevalidationFailed);
                return result;
            }
            dispatch_authorization_expires_unix_seconds =
                binding.authorization_expires_unix_seconds;
        }

        // Refresh governance after provider revalidation and immediately before dispatch.
        const auto current_decision = governance_->Get(decision_id);
        if (!current_decision.Ok())
        {
            fail_before_dispatch("governance_decision_unavailable",
                CognitiveError::GovernanceRequired);
            return result;
        }
        if (current_decision.value.status != sovereign::governance::DecisionStatus::Approved ||
            current_decision.value.action != "execute-plan" ||
            current_decision.value.summary != (sequence.intent_plan_sha256.empty()
                ? "Sequence execution for: " + sequence.goal
                : "Execute typed intent plan: " + sequence.plan_sha256) ||
            current_decision.value.evidence_ref != "plan://" + sequence.plan_sha256 ||
            !SamePrincipal(current_decision.value.requester, sequence.requester))
        {
            fail_before_dispatch("governance_decision_no_longer_approved",
                CognitiveError::NotApproved);
            return result;
        }
        if (dispatch_authorization_expires_unix_seconds != 0 &&
            NowUnixSeconds() >= dispatch_authorization_expires_unix_seconds)
        {
            fail_before_dispatch("capability_authorization_expired_before_dispatch",
                CognitiveError::AuthorizationRevalidationFailed);
            return result;
        }

        StepExecutionReceipt receipt;
        bool executor_threw = false;

        try
        {
            receipt = executor(step);
        }
        catch (...)
        {
            executor_threw = true;
            receipt.detail = "executor_exception";
        }

        if (!receipt.completed || receipt.evidence_ref.empty())
        {
            step.verification_detail = receipt.detail.empty()
                ? "execution_failed_or_missing_evidence"
                : receipt.detail;
            const bool may_have_dispatched = executor_threw || receipt.completed ||
                receipt.dispatch_state != StepDispatchState::NotDispatched;
            if (may_have_dispatched)
            {
                step.status = ExecutionStatus::Indeterminate;
                executed.status = ExecutionStatus::Indeterminate;
                const auto ledger_result = replay_ledger.MarkIndeterminate(
                    ledger_key, step_index, step.verification_detail);
                result.error = ledger_result == ExecutionLedgerError::Ok
                    ? CognitiveError::ExecutionIndeterminate
                    : CognitiveError::PersistenceFailure;
            }
            else
            {
                step.status = ExecutionStatus::Failed;
                executed.status = ExecutionStatus::Failed;
                const auto ledger_failure = replay_ledger.Fail(ledger_key, step.verification_detail);
                result.error = ledger_failure == ExecutionLedgerError::Ok
                    ? CognitiveError::ExecutionFailed
                    : CognitiveError::PersistenceFailure;
            }
            result.value = std::move(executed);
            return result;
        }

        StepVerificationResult verification;
        bool verifier_threw = false;
        try
        {
            verification = verifier->Verify(step, receipt);
        }
        catch (...)
        {
            verifier_threw = true;
            verification.detail = "verifier_exception";
        }

        if (verifier_threw || !verification.verified ||
            verification.evidence_ref.empty() ||
            verification.evidence_ref != receipt.evidence_ref)
        {
            step.status = ExecutionStatus::Indeterminate;
            step.verification_detail = verification.detail.empty()
                ? "independent_verification_failed_after_dispatch"
                : verification.detail;
            executed.status = ExecutionStatus::Indeterminate;
            const auto ledger_result = replay_ledger.MarkIndeterminate(
                ledger_key, step_index, step.verification_detail);
            result.error = ledger_result == ExecutionLedgerError::Ok
                ? CognitiveError::ExecutionIndeterminate
                : CognitiveError::PersistenceFailure;
            result.value = std::move(executed);
            return result;
        }

        const auto recorded = replay_ledger.RecordVerifiedStep(
            ledger_key, step_index, receipt.evidence_ref, verification.detail);
        if (recorded != ExecutionLedgerError::Ok)
        {
            step.status = ExecutionStatus::Indeterminate;
            step.verification_detail = "durable_execution_receipt_commit_failed_after_dispatch";
            executed.status = ExecutionStatus::Indeterminate;
            const auto ledger_result = replay_ledger.MarkIndeterminate(
                ledger_key, step_index, step.verification_detail);
            result.error = ledger_result == ExecutionLedgerError::Ok
                ? CognitiveError::ExecutionIndeterminate
                : CognitiveError::PersistenceFailure;
            result.value = std::move(executed);
            return result;
        }

        step.status = ExecutionStatus::Completed;
        step.evidence_ref = std::move(receipt.evidence_ref);
        step.verification_detail = std::move(verification.detail);
    }

    const auto completed = replay_ledger.Complete(ledger_key);
    if (completed != ExecutionLedgerError::Ok)
    {
        executed.status = ExecutionStatus::Indeterminate;
        const auto ledger_result = replay_ledger.MarkIndeterminate(
            ledger_key, sequence.steps.size(), "durable_execution_completion_commit_failed");
        result.error = ledger_result == ExecutionLedgerError::Ok
            ? CognitiveError::ExecutionIndeterminate
            : CognitiveError::PersistenceFailure;
        result.value = std::move(executed);
        return result;
    }

    executed.status = ExecutionStatus::Completed;
    if (memory_ != nullptr && sequence.intent_plan_sha256.empty())
    {
        sovereign::memory::MemoryRecord rec;
        rec.author = sequence.requester;
        rec.tags = {"cognitive", "orchestration", "execution_receipt"};
        rec.body = "goal:" + sequence.goal + "|plan_sha256=" +
            sequence.plan_sha256 + "|steps=" + std::to_string(executed.steps.size());
        rec.importance = 0.8;
        rec.created_unix_seconds = NowUnixSeconds();
        static_cast<void>(memory_->Append(rec));
    }

    result.value = std::move(executed);
    return result;
}

} // namespace sovereign::cognitive
