#include "governance_service.hpp"
#include "memory_engine.hpp"
#include "orchestration_engine.hpp"
#include "cognitive_service.hpp"
#include "sqlite_execution_replay_ledger.hpp"
#include "test_require.hpp"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <sys/stat.h>
#include <utility>

class TestCapabilityDiscovery final : public sovereign::cognitive::CapabilityDiscoveryProvider
{
public:
    std::vector<sovereign::cognitive::CapabilityCandidate> Discover(
        const sovereign::cognitive::OperationRequirement& requirement) const override
    {
        sovereign::cognitive::CapabilityCandidate candidate;
        candidate.candidate_id = "test-candidate";
        candidate.provider_id = "test-provider";
        candidate.capability_id = requirement.capability_id;
        candidate.operation_id = requirement.operation_id;
        candidate.workspace_scope = requirement.workspace_scope;
        candidate.resource_scopes = requirement.resource_scopes;
        candidate.availability = sovereign::cognitive::CapabilityAvailability::Available;
        candidate.provenance = "test-discovery";
        candidate.evidence_refs = {"test://candidate"};
        candidate.constraints = "read-only:test";
        return {candidate};
    }
};

class TestCapabilityAuthorization final : public sovereign::cognitive::CapabilityAuthorizationProvider
{
public:
    sovereign::cognitive::CapabilityAuthorizationStatus status{
        sovereign::cognitive::CapabilityAuthorizationStatus::Permitted};
    mutable int revalidation_calls{0};
    sovereign::cognitive::CapabilityAuthorizationStatus revalidation_status{
        sovereign::cognitive::CapabilityAuthorizationStatus::Permitted};
    std::string revalidation_decision_ref;
    std::string revalidation_policy_version;
    std::string revalidation_provider_trust_ref;
    std::uint64_t authorization_expiry{std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t revalidation_expiry{0};
    bool revalidation_fail{false};
    bool revoke_on_second_revalidation{false};
    std::function<void()> on_revalidate;
    mutable sovereign::PrincipalId revalidation_requester{};
    mutable std::string revalidation_plan_sha256;
    mutable sovereign::cognitive::OperationRequirement revalidation_requirement;
    mutable sovereign::cognitive::CapabilityCandidate revalidation_candidate;

    sovereign::cognitive::CapabilityAuthorizationResult Authorize(
        const sovereign::PrincipalId&,
        const std::string&,
        const sovereign::cognitive::OperationRequirement&,
        const sovereign::cognitive::CapabilityCandidate&) const override
    {
        return {status, "test://authorization", "test authorization evidence",
            "policy-v1", "trust://test-provider/v1", authorization_expiry};
    }

    sovereign::cognitive::CapabilityAuthorizationResult Revalidate(
        const sovereign::PrincipalId& requester,
        const std::string& plan_sha256,
        const sovereign::cognitive::OperationRequirement& requirement,
        const sovereign::cognitive::CapabilityCandidate& candidate,
        const std::string& decision_ref,
        const std::string& policy_version,
        const std::string& provider_trust_ref,
        std::uint64_t expires_unix_seconds) const override
    {
        revalidation_requester = requester;
        revalidation_plan_sha256 = plan_sha256;
        revalidation_requirement = requirement;
        revalidation_candidate = candidate;
        ++revalidation_calls;
        if (revalidation_fail)
            throw std::runtime_error("revalidation provider failed");
        if (on_revalidate)
            on_revalidate();
        const auto current_status = revoke_on_second_revalidation && revalidation_calls == 2
            ? sovereign::cognitive::CapabilityAuthorizationStatus::Revoked
            : revalidation_status;
        return {
            current_status,
            revalidation_decision_ref.empty() ? decision_ref : revalidation_decision_ref,
            "test authorization revalidation",
            revalidation_policy_version.empty() ? policy_version : revalidation_policy_version,
            revalidation_provider_trust_ref.empty() ? provider_trust_ref : revalidation_provider_trust_ref,
            revalidation_expiry == 0 ? expires_unix_seconds : revalidation_expiry};
    }
};

class LegacyCapabilityAuthorization final : public sovereign::cognitive::CapabilityAuthorizationProvider
{
public:
    sovereign::cognitive::CapabilityAuthorizationResult Authorize(
        const sovereign::PrincipalId&,
        const std::string&,
        const sovereign::cognitive::OperationRequirement&,
        const sovereign::cognitive::CapabilityCandidate&) const override
    {
        return {
            sovereign::cognitive::CapabilityAuthorizationStatus::Permitted,
            "legacy://authorization",
            "legacy provider has no dispatch-time revalidator",
            "policy-v1",
            "trust://legacy-provider/v1",
            std::numeric_limits<std::uint64_t>::max()};
    }
};

class TestStepVerifier final : public sovereign::cognitive::StepVerifier
{
public:
    using Handler = std::function<sovereign::cognitive::StepVerificationResult(
        const sovereign::cognitive::OrchestrationStep&,
        const sovereign::cognitive::StepExecutionReceipt&)>;

    explicit TestStepVerifier(Handler handler)
        : handler_(std::move(handler))
    {
    }

    sovereign::cognitive::StepVerificationResult Verify(
        const sovereign::cognitive::OrchestrationStep& step,
        const sovereign::cognitive::StepExecutionReceipt& receipt) const override
    {
        return handler_(step, receipt);
    }

private:
    Handler handler_;
};

int main()
{
    using namespace sovereign;
    using namespace sovereign::cognitive;
    namespace gov = sovereign::governance;

    const auto root = std::filesystem::temp_directory_path() / "sov_orchestration_engine";
    const auto gov_dir = root / "governance";
    const auto mem_dir = root / "memory";
    const auto ledger_dir = root / "ledger";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(gov_dir, ec);
    REQUIRE(!ec);
    std::filesystem::create_directories(mem_dir, ec);
    REQUIRE(!ec);
    std::filesystem::create_directories(ledger_dir, ec);
    REQUIRE(!ec);
    REQUIRE(chmod(ledger_dir.c_str(), S_IRWXU) == 0);

    gov::GovernanceService governance;
    REQUIRE(governance.Open(gov_dir) == gov::GovernanceError::Ok);

    memory::MemoryEngine memory;
    REQUIRE(memory.Open(mem_dir) == memory::MemoryError::Ok);

    executor::SqliteExecutionReplayLedger ledger((ledger_dir / "execution.sqlite3").string());
    REQUIRE(ledger.Ready());
    REQUIRE(ledger.Durable());

    CognitiveService cognitive(governance, &memory);
    PrincipalId requester{};
    requester.bytes[0] = 13;
    gov::PrincipalId owner{};
    owner.bytes[0] = 1;

    auto build_approved = [&](const std::string& goal) {
        ExecutionPlan plan;
        plan.requester = requester;
        plan.goal = goal;
        plan.created_unix_seconds = 1;
        plan.steps = {
            PlanStep{"inspect", "Check state", false, {}, {}, {}, {}},
            PlanStep{"recommend", "Request approval", true, {}, {}, {}, {}},
            PlanStep{"execute", "Run approved action", true, {}, {}, {}, {}}};
        plan.confidence = 0.9;
        plan.uncertainty_notes = "Governance-gated";
        auto sequence = cognitive.BuildExecutionSequence(plan);
        REQUIRE(sequence.Ok());
        gov::DecisionId decision{};
        decision.bytes = sequence.value.decision_id;
        REQUIRE(governance.Approve(owner, true, decision, "owner approved exact plan").Ok());
        return std::pair<ExecutionSequence, gov::DecisionId>{sequence.value, decision};
    };

    auto [sequence, decision] = build_approved("Ship canary build after approval");
    REQUIRE(sequence.steps.size() == 3);
    REQUIRE(sequence.steps[0].status == ExecutionStatus::Queued);
    REQUIRE(sequence.steps[1].requires_governance);
    REQUIRE(sequence.steps[2].requires_governance);

    // Typed intent is carried into the governance-bound sequence digest.
    ExecutionPlan typed_execution_plan;
    typed_execution_plan.requester = requester;
    typed_execution_plan.goal = "Build and verify a release candidate";
    typed_execution_plan.created_unix_seconds = 2;
    PlanStep typed_step;
    typed_step.action = "validate";
    typed_step.detail = "Run the requested release validation";
    typed_step.requires_governance = true;
    typed_step.requirement_id = "req.release-validation";
    typed_step.capability_id = "build.execute";
    typed_step.operation_id = "build.release-validation";
    typed_step.workspace_scope = "workspace.engineering";
    typed_execution_plan.steps = {typed_step};

    IntentPlan typed_intent;
    typed_intent.intent.id.bytes[0] = 4;
    typed_intent.intent.requester = requester;
    typed_intent.intent.objective = typed_execution_plan.goal;
    typed_intent.intent.workspace_scope = "workspace.engineering";
    typed_intent.intent.resource_scopes = {
        IntentResourceScope{"repository", "sovereign-os", "read"}};
    typed_intent.intent.uncertainty = 0.1;
    typed_intent.uncertainty = 0.15;
    OperationRequirement typed_requirement;
    typed_requirement.requirement_id = "req.release-validation";
    typed_requirement.capability_id = "build.execute";
    typed_requirement.operation_id = "build.release-validation";
    typed_requirement.workspace_scope = "workspace.engineering";
    typed_requirement.resource_scopes = {
        IntentResourceScope{"repository", "sovereign-os", "read"}};
    typed_requirement.risk = OperationRisk::Moderate;
    typed_requirement.reversible = true;
    typed_requirement.uncertainty = 0.1;
    typed_intent.requirements = {typed_requirement};

    TestCapabilityDiscovery typed_discovery;
    TestCapabilityAuthorization typed_authorization;
    const auto typed_assessment = AssessIntentCapabilities(
        typed_intent, typed_discovery, typed_authorization);
    REQUIRE(typed_assessment.Authorized());
    REQUIRE(typed_assessment.Matches(typed_intent));
    REQUIRE(typed_assessment.Bindings().size() == typed_intent.requirements.size());
    auto typed_sequence_result = cognitive.BuildExecutionSequence(
        typed_execution_plan, typed_intent, typed_assessment);
    REQUIRE(typed_sequence_result.Ok());
    auto typed_sequence = typed_sequence_result.value;
    REQUIRE(typed_sequence.intent_plan_sha256 == ComputeIntentPlanSha256(typed_intent));
    REQUIRE(!typed_sequence.intent_plan_sha256.empty());
    REQUIRE(typed_sequence.operation_requirements.size() == 1);
    REQUIRE(typed_sequence.steps.size() == 1);
    REQUIRE(typed_sequence.steps[0].has_operation_requirement);
    REQUIRE(typed_sequence.steps[0].operation_requirement.operation_id ==
        "build.release-validation");
    REQUIRE(!typed_sequence.steps[0].candidate_id.empty());
    gov::DecisionId typed_decision{};
    typed_decision.bytes = typed_sequence.decision_id;
    REQUIRE(governance.Approve(owner, true, typed_decision,
        "owner approved typed intent plan").Ok());

    int typed_executor_calls = 0;
    const TestStepVerifier typed_verifier([](
        const OrchestrationStep&, const StepExecutionReceipt& receipt) {
        return StepVerificationResult{receipt.completed, "typed verification", receipt.evidence_ref};
    });
    auto make_typed_approved = [&](const std::string& goal)
        -> std::optional<std::pair<ExecutionSequence, gov::DecisionId>> {
        auto plan = typed_execution_plan;
        plan.goal = goal;
        auto intent = typed_intent;
        intent.intent.objective = goal;
        ++intent.intent.id.bytes[1];
        const auto assessment = AssessIntentCapabilities(intent, typed_discovery, typed_authorization);
        if (!assessment.Authorized())
            return std::nullopt;
        const auto built = cognitive.BuildExecutionSequence(plan, intent, assessment);
        if (!built.Ok())
            return std::nullopt;
        gov::DecisionId decision{};
        decision.bytes = built.value.decision_id;
        if (!governance.Approve(owner, true, decision, "owner approved " + goal).Ok())
            return std::nullopt;
        return std::make_pair(built.value, decision);
    };

    auto expect_revalidation_denied = [&](const std::string& goal,
        CapabilityAuthorizationStatus status) {
        const auto prepared = make_typed_approved(goal);
        if (!prepared.has_value())
            return false;
        typed_authorization.revalidation_status = status;
        typed_authorization.revalidation_decision_ref.clear();
        typed_authorization.revalidation_policy_version.clear();
        typed_authorization.revalidation_provider_trust_ref.clear();
        typed_authorization.revalidation_expiry = 0;
        int dispatch_calls = 0;
        const auto denied = cognitive.ExecuteApprovedSequence(
            prepared->first, prepared->second,
            [&](const OrchestrationStep&) {
                ++dispatch_calls;
                return StepExecutionReceipt{true, "unexpected dispatch", "unexpected://evidence"};
            },
            &typed_verifier, &typed_authorization, ledger);
        typed_authorization.revalidation_status = CapabilityAuthorizationStatus::Permitted;
        return denied.error == CognitiveError::AuthorizationRevalidationFailed &&
            dispatch_calls == 0;
    };

    REQUIRE(expect_revalidation_denied("Reject revoked capability decision",
        CapabilityAuthorizationStatus::Revoked));
    REQUIRE(expect_revalidation_denied("Reject expired capability decision",
        CapabilityAuthorizationStatus::Expired));
    REQUIRE(expect_revalidation_denied("Reject stale authorization evidence",
        CapabilityAuthorizationStatus::Stale));
    REQUIRE(expect_revalidation_denied("Reject changed capability scope",
        CapabilityAuthorizationStatus::ScopeMismatch));
    REQUIRE(expect_revalidation_denied("Reject untrusted provider drift",
        CapabilityAuthorizationStatus::ProviderUntrusted));
    REQUIRE(expect_revalidation_denied("Reject changed authorization policy",
        CapabilityAuthorizationStatus::PolicyChanged));

    auto policy_drift = make_typed_approved("Reject policy-version drift");
    REQUIRE(policy_drift.has_value());
    typed_authorization.revalidation_policy_version = "policy-v2";
    int policy_drift_dispatches = 0;
    auto policy_drift_result = cognitive.ExecuteApprovedSequence(
        policy_drift->first, policy_drift->second,
        [&](const OrchestrationStep&) {
            ++policy_drift_dispatches;
            return StepExecutionReceipt{true, "unexpected dispatch", "unexpected://policy"};
        },
        &typed_verifier, &typed_authorization, ledger);
    REQUIRE(policy_drift_result.error == CognitiveError::AuthorizationRevalidationFailed);
    REQUIRE(policy_drift_dispatches == 0);
    typed_authorization.revalidation_policy_version.clear();

    auto trust_drift = make_typed_approved("Reject provider trust-reference drift");
    REQUIRE(trust_drift.has_value());
    typed_authorization.revalidation_provider_trust_ref = "trust://different-provider";
    int trust_drift_dispatches = 0;
    auto trust_drift_result = cognitive.ExecuteApprovedSequence(
        trust_drift->first, trust_drift->second,
        [&](const OrchestrationStep&) {
            ++trust_drift_dispatches;
            return StepExecutionReceipt{true, "unexpected dispatch", "unexpected://trust"};
        },
        &typed_verifier, &typed_authorization, ledger);
    REQUIRE(trust_drift_result.error == CognitiveError::AuthorizationRevalidationFailed);
    REQUIRE(trust_drift_dispatches == 0);
    typed_authorization.revalidation_provider_trust_ref.clear();

    auto decision_drift = make_typed_approved("Reject authorization-decision reference drift");
    REQUIRE(decision_drift.has_value());
    typed_authorization.revalidation_decision_ref = "test://different-decision";
    int decision_drift_dispatches = 0;
    auto decision_drift_result = cognitive.ExecuteApprovedSequence(
        decision_drift->first, decision_drift->second,
        [&](const OrchestrationStep&) {
            ++decision_drift_dispatches;
            return StepExecutionReceipt{true, "unexpected dispatch", "unexpected://decision"};
        },
        &typed_verifier, &typed_authorization, ledger);
    REQUIRE(decision_drift_result.error == CognitiveError::AuthorizationRevalidationFailed);
    REQUIRE(decision_drift_dispatches == 0);
    typed_authorization.revalidation_decision_ref.clear();

    auto provider_failure = make_typed_approved("Fail closed when authorization revalidation throws");
    REQUIRE(provider_failure.has_value());
    typed_authorization.revalidation_fail = true;
    int provider_failure_dispatches = 0;
    auto provider_failure_result = cognitive.ExecuteApprovedSequence(
        provider_failure->first, provider_failure->second,
        [&](const OrchestrationStep&) {
            ++provider_failure_dispatches;
            return StepExecutionReceipt{true, "unexpected dispatch", "unexpected://provider-failure"};
        },
        &typed_verifier, &typed_authorization, ledger);
    REQUIRE(provider_failure_result.error == CognitiveError::AuthorizationRevalidationFailed);
    REQUIRE(provider_failure_dispatches == 0);
    typed_authorization.revalidation_fail = false;

    typed_authorization.authorization_expiry = 1;
    auto expired_snapshot = make_typed_approved("Reject locally expired authorization snapshot");
    REQUIRE(expired_snapshot.has_value());
    typed_authorization.authorization_expiry = std::numeric_limits<std::uint64_t>::max();
    const int revalidations_before_expiry = typed_authorization.revalidation_calls;
    int expired_snapshot_dispatches = 0;
    auto expired_snapshot_result = cognitive.ExecuteApprovedSequence(
        expired_snapshot->first, expired_snapshot->second,
        [&](const OrchestrationStep&) {
            ++expired_snapshot_dispatches;
            return StepExecutionReceipt{true, "unexpected dispatch", "unexpected://expired"};
        },
        &typed_verifier, &typed_authorization, ledger);
    REQUIRE(expired_snapshot_result.error == CognitiveError::AuthorizationRevalidationFailed);
    REQUIRE(expired_snapshot_dispatches == 0);
    REQUIRE(typed_authorization.revalidation_calls == revalidations_before_expiry);

    int missing_revalidator_dispatches = 0;
    auto missing_revalidator = cognitive.ExecuteApprovedSequence(
        typed_sequence, typed_decision,
        [&](const OrchestrationStep&) {
            ++missing_revalidator_dispatches;
            return StepExecutionReceipt{};
        },
        &typed_verifier, ledger);
    REQUIRE(missing_revalidator.error == CognitiveError::ExecutionUnavailable);
    REQUIRE(missing_revalidator_dispatches == 0);

    LegacyCapabilityAuthorization legacy_authorization;
    auto legacy_intent = typed_intent;
    ++legacy_intent.intent.id.bytes[15];
    legacy_intent.intent.objective = "Legacy authorization provider must fail closed";
    auto legacy_assessment = AssessIntentCapabilities(
        legacy_intent, typed_discovery, legacy_authorization);
    REQUIRE(legacy_assessment.Authorized());
    auto legacy_plan = typed_execution_plan;
    legacy_plan.goal = legacy_intent.intent.objective;
    auto legacy_sequence_result = cognitive.BuildExecutionSequence(
        legacy_plan, legacy_intent, legacy_assessment);
    REQUIRE(legacy_sequence_result.Ok());
    auto legacy_sequence = legacy_sequence_result.value;
    gov::DecisionId legacy_decision{};
    legacy_decision.bytes = legacy_sequence.decision_id;
    REQUIRE(governance.Approve(owner, true, legacy_decision,
        "owner approved legacy provider fail-closed test").Ok());
    int legacy_dispatches = 0;
    auto legacy_result = cognitive.ExecuteApprovedSequence(
        legacy_sequence, legacy_decision,
        [&](const OrchestrationStep&) {
            ++legacy_dispatches;
            return StepExecutionReceipt{true, "unexpected legacy dispatch", "legacy://unexpected"};
        },
        &typed_verifier, &legacy_authorization, ledger);
    REQUIRE(legacy_result.error == CognitiveError::AuthorizationRevalidationFailed);
    REQUIRE(legacy_dispatches == 0);

    auto tampered_policy_sequence = typed_sequence;
    tampered_policy_sequence.capability_bindings[0].authorization_policy_version = "policy-tampered";
    auto tampered_policy = cognitive.ExecuteApprovedSequence(
        tampered_policy_sequence, typed_decision,
        [&](const OrchestrationStep&) {
            ++typed_executor_calls;
            return StepExecutionReceipt{};
        },
        &typed_verifier, ledger);
    REQUIRE(tampered_policy.error == CognitiveError::IntegrityFailure);
    REQUIRE(typed_executor_calls == 0);

    auto tampered_trust_sequence = typed_sequence;
    tampered_trust_sequence.capability_bindings[0].provider_trust_ref = "trust://tampered";
    auto tampered_trust = cognitive.ExecuteApprovedSequence(
        tampered_trust_sequence, typed_decision,
        [&](const OrchestrationStep&) {
            ++typed_executor_calls;
            return StepExecutionReceipt{};
        },
        &typed_verifier, ledger);
    REQUIRE(tampered_trust.error == CognitiveError::IntegrityFailure);
    REQUIRE(typed_executor_calls == 0);

    auto tampered_typed_sequence = typed_sequence;
    tampered_typed_sequence.operation_requirements[0].risk = OperationRisk::Critical;
    auto typed_tamper_result = cognitive.ExecuteApprovedSequence(
        tampered_typed_sequence, typed_decision,
        [&](const OrchestrationStep&) {
            ++typed_executor_calls;
            return StepExecutionReceipt{};
        },
        &typed_verifier, ledger);
    REQUIRE(typed_tamper_result.error == CognitiveError::IntegrityFailure);
    REQUIRE(typed_executor_calls == 0);

    auto tampered_step_sequence = typed_sequence;
    tampered_step_sequence.steps[0].operation_requirement.operation_id = "unapproved.operation";
    auto tampered_step = cognitive.ExecuteApprovedSequence(
        tampered_step_sequence, typed_decision,
        [&](const OrchestrationStep&) {
            ++typed_executor_calls;
            return StepExecutionReceipt{};
        },
        &typed_verifier, ledger);
    REQUIRE(tampered_step.error == CognitiveError::IntegrityFailure);
    REQUIRE(typed_executor_calls == 0);

    auto tampered_binding_sequence = typed_sequence;
    tampered_binding_sequence.capability_bindings[0].candidate_id = "substituted-candidate";
    auto tampered_binding = cognitive.ExecuteApprovedSequence(
        tampered_binding_sequence, typed_decision,
        [&](const OrchestrationStep&) {
            ++typed_executor_calls;
            return StepExecutionReceipt{};
        },
        &typed_verifier, ledger);
    REQUIRE(tampered_binding.error == CognitiveError::IntegrityFailure);
    REQUIRE(typed_executor_calls == 0);

    auto tampered_availability_sequence = typed_sequence;
    tampered_availability_sequence.capability_bindings[0].candidate_availability =
        CapabilityAvailability::Untrusted;
    auto tampered_availability = cognitive.ExecuteApprovedSequence(
        tampered_availability_sequence, typed_decision,
        [&](const OrchestrationStep&) {
            ++typed_executor_calls;
            return StepExecutionReceipt{};
        },
        &typed_verifier, ledger);
    REQUIRE(tampered_availability.error == CognitiveError::IntegrityFailure);
    REQUIRE(typed_executor_calls == 0);

    auto tampered_constraints_sequence = typed_sequence;
    tampered_constraints_sequence.capability_bindings[0].constraints = "changed-after-authorization";
    auto tampered_constraints = cognitive.ExecuteApprovedSequence(
        tampered_constraints_sequence, typed_decision,
        [&](const OrchestrationStep&) {
            ++typed_executor_calls;
            return StepExecutionReceipt{};
        },
        &typed_verifier, ledger);
    REQUIRE(tampered_constraints.error == CognitiveError::IntegrityFailure);
    REQUIRE(typed_executor_calls == 0);

    int typed_verified_calls = 0;
    const TestStepVerifier typed_success_verifier([&](
        const OrchestrationStep& step, const StepExecutionReceipt& receipt) {
        ++typed_verified_calls;
        const bool binding_valid = step.has_operation_requirement &&
            step.candidate_id == "test-candidate" &&
            step.provider_id == "test-provider" &&
            !step.authorization_decision_ref.empty() &&
            step.operation_requirement.operation_id == "build.release-validation";
        return StepVerificationResult{
            binding_valid && receipt.completed,
            "typed operation and provider binding independently checked",
            receipt.evidence_ref};
    });
    typed_authorization.revalidation_calls = 0;
    auto typed_success = cognitive.ExecuteApprovedSequence(
        typed_sequence, typed_decision,
        [&](const OrchestrationStep& step) {
            ++typed_executor_calls;
            REQUIRE(step.has_operation_requirement);
            REQUIRE(step.operation_requirement.capability_id == "build.execute");
            REQUIRE(step.candidate_id == "test-candidate");
            REQUIRE(step.provider_id == "test-provider");
            return StepExecutionReceipt{true, "typed operation dispatched", "typed-evidence://1"};
        },
        &typed_success_verifier, &typed_authorization, ledger);
    REQUIRE(typed_success.Ok());
    REQUIRE(typed_executor_calls == 1);
    REQUIRE(typed_verified_calls == 1);
    REQUIRE(typed_authorization.revalidation_calls == 1);
    REQUIRE(typed_authorization.revalidation_requester.bytes == typed_intent.intent.requester.bytes);
    REQUIRE(typed_authorization.revalidation_plan_sha256 == typed_sequence.intent_plan_sha256);
    REQUIRE(typed_authorization.revalidation_requirement.requirement_id ==
        typed_requirement.requirement_id);
    REQUIRE(typed_authorization.revalidation_candidate.availability ==
        CapabilityAvailability::Available);
    REQUIRE(typed_authorization.revalidation_candidate.constraints == "read-only:test");

    auto mismatched_step_plan = typed_execution_plan;
    mismatched_step_plan.steps[0].operation_id = "unapproved.operation";
    REQUIRE(cognitive.BuildExecutionSequence(
        mismatched_step_plan, typed_intent, typed_assessment).error == CognitiveError::Unauthorized);

    auto graph_intent = typed_intent;
    auto inspect_requirement = typed_requirement;
    inspect_requirement.requirement_id = "req.inspect";
    inspect_requirement.capability_id = "repository.read";
    inspect_requirement.operation_id = "repository.inspect";
    inspect_requirement.risk = OperationRisk::ReadOnly;
    inspect_requirement.dependency_ids.clear();
    auto validate_requirement = typed_requirement;
    validate_requirement.requirement_id = "req.validate";
    validate_requirement.dependency_ids = {"req.inspect"};
    graph_intent.requirements = {inspect_requirement, validate_requirement};
    const auto graph_assessment = AssessIntentCapabilities(
        graph_intent, typed_discovery, typed_authorization);
    REQUIRE(graph_assessment.Authorized());

    auto graph_execution = typed_execution_plan;
    PlanStep inspect_step;
    inspect_step.action = "inspect";
    inspect_step.detail = "Inspect declared repository";
    inspect_step.requirement_id = "req.inspect";
    inspect_step.capability_id = "repository.read";
    inspect_step.operation_id = "repository.inspect";
    inspect_step.workspace_scope = "workspace.engineering";
    PlanStep validate_step = typed_step;
    validate_step.requirement_id = "req.validate";
    graph_execution.steps = {inspect_step, validate_step};
    auto graph_sequence_result = cognitive.BuildExecutionSequence(
        graph_execution, graph_intent, graph_assessment);
    REQUIRE(graph_sequence_result.Ok());
    auto graph_sequence = graph_sequence_result.value;
    gov::DecisionId graph_decision{};
    graph_decision.bytes = graph_sequence.decision_id;
    REQUIRE(governance.Approve(owner, true, graph_decision,
        "owner approved two-step typed graph").Ok());
    const TestStepVerifier graph_verifier([](
        const OrchestrationStep&, const StepExecutionReceipt& receipt) {
        return StepVerificationResult{receipt.completed, "graph verification", receipt.evidence_ref};
    });
    typed_authorization.revalidation_calls = 0;
    typed_authorization.revoke_on_second_revalidation = true;
    int graph_executor_calls = 0;
    auto graph_dispatch = cognitive.ExecuteApprovedSequence(
        graph_sequence, graph_decision,
        [&](const OrchestrationStep& step) {
            ++graph_executor_calls;
            return StepExecutionReceipt{true, "graph step dispatched",
                "graph-evidence://" + step.action};
        },
        &graph_verifier, &typed_authorization, ledger);
    REQUIRE(graph_dispatch.error == CognitiveError::AuthorizationRevalidationFailed);
    REQUIRE(graph_executor_calls == 1);
    REQUIRE(graph_dispatch.value.steps[0].status == ExecutionStatus::Completed);
    REQUIRE(graph_dispatch.value.steps[1].status == ExecutionStatus::Failed);
    typed_authorization.revoke_on_second_revalidation = false;

    auto governance_revoke_intent = graph_intent;
    ++governance_revoke_intent.intent.id.bytes[14];
    governance_revoke_intent.intent.objective = "Owner revokes approval between execution steps";
    const auto governance_revoke_assessment = AssessIntentCapabilities(
        governance_revoke_intent, typed_discovery, typed_authorization);
    REQUIRE(governance_revoke_assessment.Authorized());
    auto governance_revoke_execution = graph_execution;
    governance_revoke_execution.goal = governance_revoke_intent.intent.objective;
    auto governance_revoke_sequence_result = cognitive.BuildExecutionSequence(
        governance_revoke_execution, governance_revoke_intent, governance_revoke_assessment);
    REQUIRE(governance_revoke_sequence_result.Ok());
    auto governance_revoke_sequence = governance_revoke_sequence_result.value;
    gov::DecisionId governance_revoke_decision{};
    governance_revoke_decision.bytes = governance_revoke_sequence.decision_id;
    REQUIRE(governance.Approve(owner, true, governance_revoke_decision,
        "owner approved revocation-between-steps test").Ok());

    typed_authorization.revalidation_calls = 0;
    int governance_revoke_dispatches = 0;
    bool governance_revoke_succeeded = false;
    auto governance_revoke_result = cognitive.ExecuteApprovedSequence(
        governance_revoke_sequence, governance_revoke_decision,
        [&](const OrchestrationStep& step) {
            ++governance_revoke_dispatches;
            if (governance_revoke_dispatches == 1)
            {
                const auto revoked = governance.Revoke(
                    owner, gov::GovernanceRole::Owner, governance_revoke_decision,
                    "Owner withdrew approval after the first execution step");
                governance_revoke_succeeded = revoked.Ok();
            }
            return StepExecutionReceipt{true, "step dispatched before revocation",
                "governance-revoke://" + step.action};
        },
        &graph_verifier, &typed_authorization, ledger);
    REQUIRE(governance_revoke_succeeded);
    REQUIRE(governance_revoke_result.error == CognitiveError::NotApproved);
    REQUIRE(governance_revoke_dispatches == 1);
    REQUIRE(governance_revoke_result.value.steps[0].status == ExecutionStatus::Completed);
    REQUIRE(governance_revoke_result.value.steps[1].status == ExecutionStatus::Failed);
    const auto governance_revoke_state = governance.Get(governance_revoke_decision);
    REQUIRE(governance_revoke_state.Ok());
    REQUIRE(governance_revoke_state.value.status == gov::DecisionStatus::Cancelled);

    auto during_revalidation_intent = graph_intent;
    ++during_revalidation_intent.intent.id.bytes[13];
    during_revalidation_intent.intent.objective =
        "Owner revokes approval during dispatch-time provider revalidation";
    const auto during_revalidation_assessment = AssessIntentCapabilities(
        during_revalidation_intent, typed_discovery, typed_authorization);
    REQUIRE(during_revalidation_assessment.Authorized());
    auto during_revalidation_execution = graph_execution;
    during_revalidation_execution.goal = during_revalidation_intent.intent.objective;
    auto during_revalidation_sequence_result = cognitive.BuildExecutionSequence(
        during_revalidation_execution, during_revalidation_intent,
        during_revalidation_assessment);
    REQUIRE(during_revalidation_sequence_result.Ok());
    const auto during_revalidation_sequence = during_revalidation_sequence_result.value;
    gov::DecisionId during_revalidation_decision{};
    during_revalidation_decision.bytes = during_revalidation_sequence.decision_id;
    REQUIRE(governance.Approve(owner, true, during_revalidation_decision,
        "owner approved revalidation-race test").Ok());

    bool revoked_during_revalidation = false;
    typed_authorization.on_revalidate = [&] {
        const auto revoked = governance.Revoke(
            owner, gov::GovernanceRole::Owner, during_revalidation_decision,
            "Owner withdrew approval during provider revalidation");
        revoked_during_revalidation = revoked.Ok();
    };
    int during_revalidation_dispatches = 0;
    auto during_revalidation_result = cognitive.ExecuteApprovedSequence(
        during_revalidation_sequence, during_revalidation_decision,
        [&](const OrchestrationStep&) {
            ++during_revalidation_dispatches;
            return StepExecutionReceipt{true, "unexpected dispatch",
                "governance-race://unexpected"};
        },
        &graph_verifier, &typed_authorization, ledger);
    typed_authorization.on_revalidate = {};
    REQUIRE(revoked_during_revalidation);
    REQUIRE(during_revalidation_result.error == CognitiveError::NotApproved);
    REQUIRE(during_revalidation_dispatches == 0);
    REQUIRE(during_revalidation_result.value.steps[0].status == ExecutionStatus::Failed);
    const auto during_revalidation_state = governance.Get(during_revalidation_decision);
    REQUIRE(during_revalidation_state.Ok());
    REQUIRE(during_revalidation_state.value.status == gov::DecisionStatus::Cancelled);

    REQUIRE(cognitive.BuildExecutionSequence(
        graph_execution, graph_intent, graph_assessment).Ok());

    std::reverse(graph_execution.steps.begin(), graph_execution.steps.end());
    REQUIRE(cognitive.BuildExecutionSequence(
        graph_execution, graph_intent, graph_assessment).error == CognitiveError::InvalidArgument);

    TestCapabilityAuthorization denied_authorization;
    denied_authorization.status = CapabilityAuthorizationStatus::Locked;
    const auto denied_assessment = AssessIntentCapabilities(
        typed_intent, typed_discovery, denied_authorization);
    REQUIRE(!denied_assessment.Authorized());
    REQUIRE(cognitive.BuildExecutionSequence(
        typed_execution_plan, typed_intent, denied_assessment).error == CognitiveError::Unauthorized);

    auto mismatched_intent = typed_intent;
    mismatched_intent.intent.objective = "Different objective";
    REQUIRE(cognitive.BuildExecutionSequence(
        typed_execution_plan, mismatched_intent, typed_assessment).error == CognitiveError::Unauthorized);

    int executed_steps = 0;
    int verified_steps = 0;
    const StepExecutor successful_executor = [&](const OrchestrationStep& step) {
        ++executed_steps;
        StepExecutionReceipt receipt;
        receipt.completed = true;
        receipt.detail = "executor completed " + step.action;
        receipt.evidence_ref = "test-evidence://" + step.action;
        return receipt;
    };
    const TestStepVerifier successful_verifier([&](const OrchestrationStep& step,
        const StepExecutionReceipt& receipt) {
        ++verified_steps;
        StepVerificationResult verification;
        verification.verified = receipt.completed &&
            receipt.evidence_ref == "test-evidence://" + step.action;
        verification.detail = "independent postcondition matched";
        verification.evidence_ref = receipt.evidence_ref;
        return verification;
    });

    auto [revoked_sequence, revoked_decision] =
        build_approved("Stop a multi-step plan after Owner revocation");
    int revoked_dispatch_calls = 0;
    bool revoke_succeeded = false;
    auto revoked_mid_sequence = cognitive.ExecuteApprovedSequence(
        revoked_sequence, revoked_decision,
        [&](const OrchestrationStep& step) {
            ++revoked_dispatch_calls;
            if (revoked_dispatch_calls == 1)
                revoke_succeeded = governance.Revoke(
                    owner, gov::GovernanceRole::Owner, revoked_decision,
                    "Owner revoked authorization during execution").Ok();
            return StepExecutionReceipt{true, "step dispatched", "test-evidence://" + step.action};
        },
        &successful_verifier, ledger);
    REQUIRE(revoke_succeeded);
    REQUIRE(revoked_mid_sequence.error == CognitiveError::NotApproved);
    REQUIRE(revoked_dispatch_calls == 1);
    REQUIRE(revoked_mid_sequence.value.steps[0].status == ExecutionStatus::Completed);
    REQUIRE(revoked_mid_sequence.value.steps[1].status == ExecutionStatus::Failed);

    auto unrelated = governance.RequestDecision(
        gov::PrincipalId{requester.bytes}, "unrelated", "not this plan", "test://other");
    REQUIRE(unrelated.Ok());
    REQUIRE(governance.Approve(owner, true, unrelated.value, "owner approved unrelated").Ok());
    auto mismatched = cognitive.ExecuteApprovedSequence(
        sequence, unrelated.value, successful_executor, &successful_verifier, ledger);
    REQUIRE(mismatched.error == CognitiveError::NotApproved);
    REQUIRE(executed_steps == 0);

    auto mutated = sequence;
    mutated.steps[0].detail += " changed after approval";
    auto tampered = cognitive.ExecuteApprovedSequence(
        mutated, decision, successful_executor, &successful_verifier, ledger);
    REQUIRE(tampered.error == CognitiveError::IntegrityFailure);
    REQUIRE(executed_steps == 0);

    auto forged_state = sequence;
    forged_state.steps[0].status = ExecutionStatus::Completed;
    forged_state.steps[0].evidence_ref = "forged://completed";
    auto forged = cognitive.ExecuteApprovedSequence(
        forged_state, decision, successful_executor, &successful_verifier, ledger);
    REQUIRE(forged.error == CognitiveError::IntegrityFailure);
    REQUIRE(executed_steps == 0);

    auto no_executor = cognitive.ExecuteApprovedSequence(
        sequence, decision, {}, &successful_verifier, ledger);
    REQUIRE(no_executor.error == CognitiveError::ExecutionUnavailable);
    auto no_verifier = cognitive.ExecuteApprovedSequence(
        sequence, decision, successful_executor, nullptr, ledger);
    REQUIRE(no_verifier.error == CognitiveError::ExecutionUnavailable);
    REQUIRE(executed_steps == 0);

    auto [failed_sequence, failed_decision] = build_approved("Reject failed execution");
    int failed_calls = 0;
    auto failed = cognitive.ExecuteApprovedSequence(
        failed_sequence, failed_decision,
        [&](const OrchestrationStep&) {
            ++failed_calls;
            StepExecutionReceipt receipt;
            receipt.detail = "executor did not complete";
            return receipt;
        },
        &successful_verifier, ledger);
    REQUIRE(failed.error == CognitiveError::ExecutionFailed);
    REQUIRE(failed.value.status == ExecutionStatus::Failed);
    REQUIRE(failed_calls == 1);
    auto failed_record = ledger.Read(
        ExecutionLedgerKey{failed_sequence.plan_sha256, failed_sequence.decision_id});
    REQUIRE(failed_record.error == ExecutionLedgerError::Ok);
    REQUIRE(failed_record.record->state == ExecutionLedgerState::Failed);
    auto failed_replay = cognitive.ExecuteApprovedSequence(
        failed_sequence, failed_decision, successful_executor, &successful_verifier, ledger);
    REQUIRE(failed_replay.error == CognitiveError::ReplayDetected);
    REQUIRE(failed_calls == 1);

    auto [partial_sequence, partial_decision] = build_approved("Persist partial failure safely");
    int partial_calls = 0;
    auto partial = cognitive.ExecuteApprovedSequence(
        partial_sequence, partial_decision,
        [&](const OrchestrationStep& step) {
            ++partial_calls;
            StepExecutionReceipt receipt;
            receipt.completed = partial_calls == 1;
            receipt.detail = partial_calls == 1 ? "first step complete" : "second step failed";
            if (receipt.completed)
                receipt.evidence_ref = "test-evidence://" + step.action;
            return receipt;
        },
        &successful_verifier, ledger);
    REQUIRE(partial.error == CognitiveError::ExecutionFailed);
    REQUIRE(partial_calls == 2);
    REQUIRE(partial.value.steps[0].status == ExecutionStatus::Completed);
    REQUIRE(partial.value.steps[1].status == ExecutionStatus::Failed);
    REQUIRE(partial.value.steps[2].status == ExecutionStatus::Queued);
    auto partial_record = ledger.Read(
        ExecutionLedgerKey{partial_sequence.plan_sha256, partial_sequence.decision_id});
    REQUIRE(partial_record.error == ExecutionLedgerError::Ok);
    REQUIRE(partial_record.record->state == ExecutionLedgerState::Failed);
    REQUIRE(partial_record.record->next_step_index == 1);
    REQUIRE(partial_record.record->verified_steps.size() == 1);
    auto partial_replay = cognitive.ExecuteApprovedSequence(
        partial_sequence, partial_decision, successful_executor, &successful_verifier, ledger);
    REQUIRE(partial_replay.error == CognitiveError::ReplayDetected);
    REQUIRE(partial_calls == 2);

    auto [verification_sequence, verification_decision] =
        build_approved("Reject failed independent verification");
    int verification_executor_calls = 0;
    const TestStepVerifier rejecting_verifier([](
        const OrchestrationStep&, const StepExecutionReceipt& receipt) {
        StepVerificationResult verification;
        verification.verified = false;
        verification.detail = "postcondition mismatch";
        verification.evidence_ref = receipt.evidence_ref;
        return verification;
    });
    auto verification_failed = cognitive.ExecuteApprovedSequence(
        verification_sequence, verification_decision,
        [&](const OrchestrationStep& step) {
            ++verification_executor_calls;
            StepExecutionReceipt receipt;
            receipt.completed = true;
            receipt.evidence_ref = "evidence://unverified/" + step.action;
            return receipt;
        },
        &rejecting_verifier, ledger);
    REQUIRE(verification_failed.error == CognitiveError::ExecutionIndeterminate);
    REQUIRE(verification_failed.value.status == ExecutionStatus::Indeterminate);
    REQUIRE(verification_executor_calls == 1);
    const auto verification_record = ledger.Read(
        ExecutionLedgerKey{verification_sequence.plan_sha256, verification_sequence.decision_id});
    REQUIRE(verification_record.error == ExecutionLedgerError::Ok);
    REQUIRE(verification_record.record->state == ExecutionLedgerState::Indeterminate);
    REQUIRE(verification_record.record->indeterminate_step_index == 0);
    REQUIRE(ledger.Claim(
        ExecutionLedgerKey{verification_sequence.plan_sha256, verification_sequence.decision_id},
        verification_sequence.steps.size()) == ExecutionLedgerError::AlreadyClaimed);

    auto [dispatch_unknown_sequence, dispatch_unknown_decision] =
        build_approved("Do not retry after provider dispatch response loss");
    int dispatch_unknown_calls = 0;
    auto dispatch_unknown = cognitive.ExecuteApprovedSequence(
        dispatch_unknown_sequence, dispatch_unknown_decision,
        [&](const OrchestrationStep&) {
            ++dispatch_unknown_calls;
            StepExecutionReceipt receipt;
            receipt.completed = false;
            receipt.dispatch_state = StepDispatchState::Dispatched;
            receipt.detail = "provider response lost after dispatch";
            return receipt;
        },
        &successful_verifier, ledger);
    REQUIRE(dispatch_unknown.error == CognitiveError::ExecutionIndeterminate);
    REQUIRE(dispatch_unknown.value.status == ExecutionStatus::Indeterminate);
    REQUIRE(dispatch_unknown_calls == 1);
    const auto dispatch_unknown_record = ledger.Read(
        ExecutionLedgerKey{dispatch_unknown_sequence.plan_sha256, dispatch_unknown_sequence.decision_id});
    REQUIRE(dispatch_unknown_record.error == ExecutionLedgerError::Ok);
    REQUIRE(dispatch_unknown_record.record->state == ExecutionLedgerState::Indeterminate);
    REQUIRE(ledger.Claim(
        ExecutionLedgerKey{dispatch_unknown_sequence.plan_sha256, dispatch_unknown_sequence.decision_id},
        dispatch_unknown_sequence.steps.size()) == ExecutionLedgerError::AlreadyClaimed);

    auto [mismatch_sequence, mismatch_decision] =
        build_approved("Reject mismatched verification evidence");
    const TestStepVerifier mismatched_verifier([](
        const OrchestrationStep&, const StepExecutionReceipt&) {
        StepVerificationResult verification;
        verification.verified = true;
        verification.detail = "verifier returned a different evidence object";
        verification.evidence_ref = "evidence://different-object";
        return verification;
    });
    auto mismatch_verification = cognitive.ExecuteApprovedSequence(
        mismatch_sequence, mismatch_decision,
        [](const OrchestrationStep&) {
            StepExecutionReceipt receipt;
            receipt.completed = true;
            receipt.evidence_ref = "evidence://executor-output";
            return receipt;
        },
        &mismatched_verifier, ledger);
    REQUIRE(mismatch_verification.error == CognitiveError::ExecutionIndeterminate);
    REQUIRE(mismatch_verification.value.status == ExecutionStatus::Indeterminate);

    auto [exception_sequence, exception_decision] =
        build_approved("Fail closed when executor throws");
    auto exception = cognitive.ExecuteApprovedSequence(
        exception_sequence, exception_decision,
        [](const OrchestrationStep&) -> StepExecutionReceipt {
            throw std::runtime_error("executor failure");
        },
        &successful_verifier, ledger);
    REQUIRE(exception.error == CognitiveError::ExecutionIndeterminate);
    REQUIRE(exception.value.status == ExecutionStatus::Indeterminate);

    verified_steps = 0;
    auto exec = cognitive.ExecuteApprovedSequence(
        sequence, decision, successful_executor, &successful_verifier, ledger);
    REQUIRE(exec.Ok());
    REQUIRE(exec.value.status == ExecutionStatus::Completed);
    REQUIRE(executed_steps == 3);
    REQUIRE(verified_steps == 3);

    auto successful_record = ledger.Read(
        ExecutionLedgerKey{sequence.plan_sha256, sequence.decision_id});
    REQUIRE(successful_record.error == ExecutionLedgerError::Ok);
    REQUIRE(successful_record.record->state == ExecutionLedgerState::Completed);
    REQUIRE(successful_record.record->next_step_index == 3);

    auto replay = cognitive.ExecuteApprovedSequence(
        sequence, decision, successful_executor, &successful_verifier, ledger);
    REQUIRE(replay.error == CognitiveError::ReplayDetected);
    REQUIRE(executed_steps == 3);
    auto completed_replay = cognitive.ExecuteApprovedSequence(
        exec.value, decision, successful_executor, &successful_verifier, ledger);
    REQUIRE(completed_replay.error == CognitiveError::NotApproved);

    for (const auto& step : exec.value.steps)
    {
        REQUIRE(step.status == ExecutionStatus::Completed);
        REQUIRE(!step.evidence_ref.empty());
        REQUIRE(!step.verification_detail.empty());
    }

    auto [closed_governance_sequence, closed_governance_decision] =
        build_approved("Block dispatch when governance closes");
    governance.Close();
    int closed_governance_dispatches = 0;
    auto closed_governance_result = cognitive.ExecuteApprovedSequence(
        closed_governance_sequence, closed_governance_decision,
        [&](const OrchestrationStep&) {
            ++closed_governance_dispatches;
            StepExecutionReceipt receipt;
            receipt.completed = true;
            receipt.detail = "must not dispatch";
            receipt.evidence_ref = "test-evidence://closed-governance";
            return receipt;
        },
        &successful_verifier, ledger);
    REQUIRE(closed_governance_result.error == CognitiveError::GovernanceRequired);
    REQUIRE(closed_governance_dispatches == 0);
    REQUIRE(governance.Get(closed_governance_decision).error == gov::GovernanceError::InvalidState);
    memory.Close();
    ledger.Close();
    REQUIRE(!ledger.Ready());
    std::filesystem::remove_all(root, ec);
    std::cout << "cognitive_orchestration_engine_smoke_test: OK\n";
    return 0;
}
