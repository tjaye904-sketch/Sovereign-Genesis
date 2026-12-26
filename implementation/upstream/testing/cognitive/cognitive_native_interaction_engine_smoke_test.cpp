#include "native_interaction.hpp"
#include "governance_service.hpp"
#include "memory_engine.hpp"
#include "sqlite_execution_replay_ledger.hpp"
#include "test_require.hpp"

#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <sys/stat.h>

namespace cognitive = sovereign::cognitive;
namespace governance = sovereign::governance;
namespace executor = sovereign::executor;
namespace memory = sovereign::memory;

class TestIntentInterpreter final : public cognitive::IntentInterpreter
{
public:
    cognitive::IntentInterpretationStatus status{
        cognitive::IntentInterpretationStatus::Complete};
    bool broaden_workspace{false};
    bool throw_on_interpret{false};
    std::vector<std::string> questions;

    cognitive::IntentInterpretation Interpret(
        const cognitive::NativeInteractionRequest& request) const override
    {
        if (throw_on_interpret)
            throw std::runtime_error("intent interpreter failure");
        cognitive::IntentInterpretation result;
        result.status = status;
        result.clarification_questions = questions;
        result.detail = "test interpretation";

        auto& plan = result.plan;
        plan.intent.requester = request.requester;
        plan.intent.objective = request.objective;
        plan.intent.workspace_scope = broaden_workspace
            ? "workspace.outside-request"
            : request.workspace_scope;
        plan.intent.constraints = request.constraints;
        plan.intent.resource_scopes = request.resource_scopes;
        plan.intent.assumptions = {"only declared workspace resources are in scope"};
        plan.intent.uncertainty = 0.1;
        plan.uncertainty = 0.1;
        plan.assumptions = {"report generation is reversible"};

        cognitive::OperationRequirement report;
        report.requirement_id = "req.report";
        report.capability_id = "cap.report";
        report.operation_id = "op.report";
        report.workspace_scope = request.workspace_scope;
        report.resource_scopes = request.resource_scopes;
        report.dependency_ids = {"req.inspect"};
        report.risk = cognitive::OperationRisk::Moderate;
        report.reversible = true;
        report.uncertainty = 0.1;

        cognitive::OperationRequirement inspect;
        inspect.requirement_id = "req.inspect";
        inspect.capability_id = "cap.inspect";
        inspect.operation_id = "op.inspect";
        inspect.workspace_scope = request.workspace_scope;
        inspect.resource_scopes = request.resource_scopes;
        inspect.risk = cognitive::OperationRisk::ReadOnly;
        inspect.reversible = true;
        inspect.uncertainty = 0.05;

        // Deliberately place the dependent operation first. The composition
        // layer must produce a dependency-safe execution order.
        plan.requirements = {report, inspect};
        return result;
    }
};

class TestCapabilityDiscovery final : public cognitive::CapabilityDiscoveryProvider
{
public:
    mutable std::size_t calls{0};

    std::vector<cognitive::CapabilityCandidate> Discover(
        const cognitive::OperationRequirement& requirement) const override
    {
        ++calls;
        cognitive::CapabilityCandidate candidate;
        candidate.candidate_id = "candidate-" + requirement.requirement_id;
        candidate.provider_id = "provider.test";
        candidate.capability_id = requirement.capability_id;
        candidate.operation_id = requirement.operation_id;
        candidate.workspace_scope = requirement.workspace_scope;
        candidate.resource_scopes = requirement.resource_scopes;
        candidate.availability = cognitive::CapabilityAvailability::Available;
        candidate.provenance = "unit-test capability catalog";
        candidate.evidence_refs = {"evidence://catalog/" + requirement.requirement_id};
        candidate.constraints = "exact workspace and resource scope";
        return {candidate};
    }
};

class TestCapabilityAuthorization final : public cognitive::CapabilityAuthorizationProvider
{
public:
    cognitive::CapabilityAuthorizationStatus status{
        cognitive::CapabilityAuthorizationStatus::Permitted};
    bool revoked{false};
    mutable std::size_t authorize_calls{0};
    mutable std::size_t revalidate_calls{0};

    cognitive::CapabilityAuthorizationResult Authorize(
        const sovereign::PrincipalId&,
        const std::string&,
        const cognitive::OperationRequirement&,
        const cognitive::CapabilityCandidate&) const override
    {
        ++authorize_calls;
        return {status, "authorization://decision/1", "test policy decision",
            "policy-v1", "trust://provider.test/v1",
            std::numeric_limits<std::uint64_t>::max()};
    }

    cognitive::CapabilityAuthorizationResult Revalidate(
        const sovereign::PrincipalId&,
        const std::string&,
        const cognitive::OperationRequirement&,
        const cognitive::CapabilityCandidate&,
        const std::string&,
        const std::string&,
        const std::string&,
        std::uint64_t) const override
    {
        ++revalidate_calls;
        return {
            revoked ? cognitive::CapabilityAuthorizationStatus::Revoked
                    : cognitive::CapabilityAuthorizationStatus::Permitted,
            "authorization://decision/1",
            revoked ? "authorization revoked" : "authorization remains current",
            "policy-v1",
            "trust://provider.test/v1",
            std::numeric_limits<std::uint64_t>::max()};
    }
};

class TestAuditSink final : public cognitive::InteractionAuditSink
{
public:
    std::vector<cognitive::InteractionAuditEvent> events;
    std::string fail_event;

    bool Append(const cognitive::InteractionAuditEvent& event) override
    {
        if (!fail_event.empty() && event.event_type == fail_event)
            return false;
        events.push_back(event);
        return true;
    }
};

class TestStepVerifier final : public cognitive::StepVerifier
{
public:
    cognitive::StepVerificationResult Verify(
        const cognitive::OrchestrationStep&,
        const cognitive::StepExecutionReceipt& receipt) const override
    {
        return {
            receipt.completed && !receipt.evidence_ref.empty(),
            "independent test verifier accepted the evidence",
            receipt.evidence_ref};
    }
};

class RejectingStepVerifier final : public cognitive::StepVerifier
{
public:
    cognitive::StepVerificationResult Verify(
        const cognitive::OrchestrationStep&,
        const cognitive::StepExecutionReceipt&) const override
    {
        return {false, "independent verifier rejected the execution evidence", {}};
    }
};

class ThrowingRecordLedger final : public cognitive::ExecutionReplayLedger
{
public:
    cognitive::ExecutionLedgerError Claim(
        const cognitive::ExecutionLedgerKey&, std::size_t) override
    {
        return cognitive::ExecutionLedgerError::Ok;
    }

    cognitive::ExecutionLedgerError RecordDispatchIntent(
        const cognitive::ExecutionLedgerKey&, std::size_t,
        const cognitive::ExecutionDispatchIntent&) override
    {
        return cognitive::ExecutionLedgerError::Ok;
    }

    cognitive::ExecutionLedgerError RecordVerifiedStep(
        const cognitive::ExecutionLedgerKey&, std::size_t,
        const std::string&, const std::string&) override
    {
        throw std::runtime_error("simulated durable ledger failure after dispatch");
    }

    cognitive::ExecutionLedgerError Complete(
        const cognitive::ExecutionLedgerKey&) override
    {
        return cognitive::ExecutionLedgerError::Ok;
    }

    cognitive::ExecutionLedgerError Fail(
        const cognitive::ExecutionLedgerKey&, const std::string&) override
    {
        return cognitive::ExecutionLedgerError::Ok;
    }

    cognitive::ExecutionLedgerError MarkIndeterminate(
        const cognitive::ExecutionLedgerKey&, std::size_t, const std::string&) override
    {
        return cognitive::ExecutionLedgerError::Ok;
    }

    cognitive::ExecutionLedgerError ResolveIndeterminate(
        const cognitive::ExecutionLedgerKey&, std::size_t,
        cognitive::ExecutionIndeterminateResolution,
        const std::string&, const std::string&) override
    {
        return cognitive::ExecutionLedgerError::Ok;
    }

    cognitive::ExecutionLedgerReadResult Read(
        const cognitive::ExecutionLedgerKey&) const override
    {
        return {};
    }
};

static cognitive::NativeInteractionRequest MakeRequest()
{
    cognitive::NativeInteractionRequest request;
    request.requester.bytes[0] = 13;
    request.objective = "prepare a scoped workspace report";
    request.workspace_scope = "workspace.test";
    request.constraints = {
        {cognitive::IntentConstraintKind::MustNot, "access resources outside the declared scope"}};
    request.resource_scopes = {{"repository", "test-project", "read-write"}};
    return request;
}

static std::size_t CountEvent(
    const TestAuditSink& audit,
    const std::string& event_type)
{
    std::size_t count = 0;
    for (const auto& event : audit.events)
        if (event.event_type == event_type)
            ++count;
    return count;
}

int main()
{
    const auto root = std::filesystem::temp_directory_path()
        / "sovereign_native_interaction_engine_smoke";
    const auto gov_dir = root / "governance";
    const auto ledger_dir = root / "ledger";
    const auto memory_dir = root / "memory";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    REQUIRE(!ec);
    std::filesystem::create_directories(gov_dir, ec);
    REQUIRE(!ec);
    std::filesystem::create_directories(ledger_dir, ec);
    REQUIRE(!ec);
    REQUIRE(chmod(ledger_dir.c_str(), S_IRWXU) == 0);

    governance::GovernanceService governance_service;
    REQUIRE(governance_service.Open(gov_dir) == governance::GovernanceError::Ok);

    executor::SqliteExecutionReplayLedger ledger(
        (ledger_dir / "execution.sqlite3").string());
    REQUIRE(ledger.Ready());
    REQUIRE(ledger.Durable());

    memory::MemoryEngine memory_engine;
    REQUIRE(memory_engine.Open(memory_dir) == memory::MemoryError::Ok);
    cognitive::CognitiveService cognitive_service(governance_service, &memory_engine);
    TestIntentInterpreter interpreter;
    TestCapabilityDiscovery discovery;
    TestCapabilityAuthorization authorization;
    TestAuditSink audit;
    cognitive::NativeInteractionEngine engine(
        cognitive_service, interpreter,
        discovery, authorization, audit);

    const auto request = MakeRequest();
    auto prepared = engine.Prepare(request);
    REQUIRE(prepared.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(prepared.prepared.has_value());
    const auto prepared_decision = cognitive_service.GetGovernanceDecision(
        prepared.prepared->Decision());
    REQUIRE(prepared_decision.Ok());
    REQUIRE(prepared_decision.value.summary ==
        "Execute typed intent plan: " + prepared.prepared->ExecutionPlanSha256());
    REQUIRE(prepared_decision.value.summary.find(request.objective) == std::string::npos);
    const auto memory_after_prepare = memory_engine.ListAll();
    REQUIRE(memory_after_prepare.Ok());
    REQUIRE(memory_after_prepare.value.empty());
    REQUIRE(prepared.prepared->AuditReady());
    REQUIRE(prepared.audit_recorded);
    REQUIRE(prepared.prepared->Sequence().steps.size() == 2);
    REQUIRE(prepared.prepared->Sequence().steps[0].action == "op.inspect");
    REQUIRE(prepared.prepared->Sequence().steps[1].action == "op.report");
    REQUIRE(discovery.calls == 2);
    REQUIRE(authorization.authorize_calls == 2);

    // Preparation never dispatches. Owner approval and a separate explicit
    // ExecuteApproved call are required to reach an executor.
    std::size_t executor_calls = 0;
    cognitive::StepExecutor step_executor = [&](const cognitive::OrchestrationStep& step) {
        ++executor_calls;
        return cognitive::StepExecutionReceipt{
            true, "operation completed",
            "evidence://execution/" + step.operation_requirement.requirement_id};
    };
    TestStepVerifier verifier;

    const auto pending_attempt = engine.ExecuteApproved(
        *prepared.prepared, step_executor, verifier, ledger);
    REQUIRE(pending_attempt.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(executor_calls == 0);
    REQUIRE(CountEvent(audit, "governance.execution_blocked") == 1);
    REQUIRE(executor_calls == 0);

    sovereign::PrincipalId owner{};
    owner.bytes[0] = 1;
    REQUIRE(governance_service.Approve(
        owner, governance::GovernanceRole::Owner,
        prepared.prepared->Decision(), "Owner approved the exact prepared plan").Ok());

    auto executed = engine.ExecuteApproved(
        *prepared.prepared, step_executor, verifier, ledger);
    REQUIRE(executed.status == cognitive::NativeInteractionStatus::Completed);
    REQUIRE(executed.execution.has_value());
    REQUIRE(executed.execution->status == cognitive::ExecutionStatus::Completed);
    REQUIRE(executed.audit_recorded);
    REQUIRE(executor_calls == 2);
    REQUIRE(authorization.revalidate_calls == 2);
    const auto memory_after_execution = memory_engine.ListAll();
    REQUIRE(memory_after_execution.Ok());
    REQUIRE(memory_after_execution.value.empty());
    REQUIRE(CountEvent(audit, "execution.dispatch_requested") == 1);
    REQUIRE(CountEvent(audit, "execution.completed") == 1);

    cognitive::ExecutionLedgerKey ledger_key{
        prepared.prepared->ExecutionPlanSha256(),
        prepared.prepared->Decision().bytes};
    const auto ledger_record = ledger.Read(ledger_key);
    REQUIRE(ledger_record.error == cognitive::ExecutionLedgerError::Ok);
    REQUIRE(ledger_record.record.has_value());
    REQUIRE(ledger_record.record->state == cognitive::ExecutionLedgerState::Completed);
    REQUIRE(ledger_record.record->verified_steps.size() == 2);

    // The composition layer must not report completion when the independent
    // verifier rejects an executor receipt after dispatch.
    TestIntentInterpreter verification_interpreter;
    TestCapabilityDiscovery verification_discovery;
    TestCapabilityAuthorization verification_authorization;
    TestAuditSink verification_audit;
    cognitive::NativeInteractionEngine verification_engine(
        cognitive_service, verification_interpreter,
        verification_discovery, verification_authorization, verification_audit);
    auto verification_prepared = verification_engine.Prepare(request);
    REQUIRE(verification_prepared.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(verification_prepared.prepared.has_value());
    REQUIRE(governance_service.Approve(
        owner, governance::GovernanceRole::Owner,
        verification_prepared.prepared->Decision(), "Owner approved verifier rejection test").Ok());
    RejectingStepVerifier rejecting_verifier;
    const auto calls_before_verifier_rejection = executor_calls;
    const auto verification_rejected = verification_engine.ExecuteApproved(
        *verification_prepared.prepared, step_executor, rejecting_verifier, ledger);
    REQUIRE(verification_rejected.status == cognitive::NativeInteractionStatus::ExecutionIndeterminate);
    REQUIRE(verification_rejected.execution.has_value());
    REQUIRE(verification_rejected.execution->status == cognitive::ExecutionStatus::Indeterminate);
    REQUIRE(executor_calls == calls_before_verifier_rejection + 1);
    REQUIRE(CountEvent(verification_audit, "execution.indeterminate") == 1);
    cognitive::ExecutionLedgerKey verification_ledger_key{
        verification_prepared.prepared->ExecutionPlanSha256(),
        verification_prepared.prepared->Decision().bytes};
    const auto verification_ledger_record = ledger.Read(verification_ledger_key);
    REQUIRE(verification_ledger_record.error == cognitive::ExecutionLedgerError::Ok);
    REQUIRE(verification_ledger_record.record.has_value());
    REQUIRE(verification_ledger_record.record->state == cognitive::ExecutionLedgerState::Indeterminate);
    const auto calls_after_verifier_rejection = executor_calls;

    // The same prepared sequence cannot be replayed, even with the same
    // still-approved decision.
    auto replay = engine.ExecuteApproved(
        *prepared.prepared, step_executor, verifier, ledger);
    REQUIRE(replay.status == cognitive::NativeInteractionStatus::ReplayBlocked);
    REQUIRE(executor_calls == calls_after_verifier_rejection);
    REQUIRE(CountEvent(audit, "execution.failed") == 1);

    // A rejected governance decision cannot be converted into execution.
    TestIntentInterpreter rejected_interpreter;
    TestCapabilityDiscovery rejected_discovery;
    TestCapabilityAuthorization rejected_authorization;
    TestAuditSink rejected_audit;
    cognitive::NativeInteractionEngine rejected_engine(
        cognitive_service, rejected_interpreter,
        rejected_discovery, rejected_authorization, rejected_audit);
    auto rejected_prepared = rejected_engine.Prepare(request);
    REQUIRE(rejected_prepared.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(rejected_prepared.prepared.has_value());
    REQUIRE(governance_service.Reject(
        owner, governance::GovernanceRole::Owner,
        rejected_prepared.prepared->Decision(), "Owner rejected this prepared plan").Ok());
    const auto calls_before_rejection = executor_calls;
    const auto rejected_attempt = rejected_engine.ExecuteApproved(
        *rejected_prepared.prepared, step_executor, verifier, ledger);
    REQUIRE(rejected_attempt.status == cognitive::NativeInteractionStatus::ApprovalRejected);
    REQUIRE(executor_calls == calls_before_rejection);
    REQUIRE(CountEvent(rejected_audit, "governance.execution_blocked") == 1);

    // Ambiguity is surfaced as a question and stops before discovery,
    // authorization, governance, or execution.
    TestIntentInterpreter clarification_interpreter;
    clarification_interpreter.status =
        cognitive::IntentInterpretationStatus::NeedsClarification;
    clarification_interpreter.questions = {"Which output format should be used?"};
    TestCapabilityDiscovery unused_discovery;
    TestCapabilityAuthorization unused_authorization;
    TestAuditSink clarification_audit;
    cognitive::NativeInteractionEngine clarification_engine(
        cognitive_service, clarification_interpreter,
        unused_discovery, unused_authorization, clarification_audit);
    const auto clarification = clarification_engine.Prepare(request);
    REQUIRE(clarification.status == cognitive::NativeInteractionStatus::NeedsClarification);
    REQUIRE(clarification.clarification_questions.size() == 1);

    TestIntentInterpreter unsupported_interpreter;
    unsupported_interpreter.status = cognitive::IntentInterpretationStatus::Unsupported;
    TestCapabilityDiscovery unsupported_discovery;
    TestCapabilityAuthorization unsupported_authorization;
    TestAuditSink unsupported_audit;
    cognitive::NativeInteractionEngine unsupported_engine(
        cognitive_service, unsupported_interpreter,
        unsupported_discovery, unsupported_authorization, unsupported_audit);
    const auto unsupported = unsupported_engine.Prepare(request);
    REQUIRE(unsupported.status == cognitive::NativeInteractionStatus::Unsupported);
    REQUIRE(unsupported_discovery.calls == 0);
    REQUIRE(unsupported_authorization.authorize_calls == 0);
    REQUIRE(unused_discovery.calls == 0);
    REQUIRE(unused_authorization.authorize_calls == 0);

    TestIntentInterpreter failed_interpreter;
    failed_interpreter.throw_on_interpret = true;
    TestCapabilityDiscovery failed_discovery;
    TestCapabilityAuthorization failed_authorization;
    TestAuditSink failed_audit;
    cognitive::NativeInteractionEngine failed_engine(
        cognitive_service, failed_interpreter,
        failed_discovery, failed_authorization, failed_audit);
    const auto interpretation_failed = failed_engine.Prepare(request);
    REQUIRE(interpretation_failed.status == cognitive::NativeInteractionStatus::InterpretationUnavailable);
    REQUIRE(failed_discovery.calls == 0);
    REQUIRE(failed_authorization.authorize_calls == 0);
    REQUIRE(CountEvent(failed_audit, "intent.interpretation_failed") == 1);

    // Even a policy auto-approval does not dispatch or substitute for Owner approval.
    governance::GovernanceRule auto_rule;
    auto_rule.action = "execute-plan";
    auto_rule.allow_auto_approval = true;
    auto_rule.minimum_auto_approve_role = governance::GovernanceRole::Operator;
    auto_rule.minimum_approval_authority_role = governance::GovernanceRole::Owner;
    governance_service.SetRule(auto_rule);
    TestIntentInterpreter auto_interpreter;
    TestCapabilityDiscovery auto_discovery;
    TestCapabilityAuthorization auto_authorization;
    TestAuditSink auto_audit;
    cognitive::NativeInteractionEngine auto_engine(
        cognitive_service, auto_interpreter,
        auto_discovery, auto_authorization, auto_audit);
    auto auto_prepared = auto_engine.Prepare(request);
    REQUIRE(auto_prepared.status == cognitive::NativeInteractionStatus::GovernanceBlocked);
    REQUIRE(auto_prepared.prepared.has_value());
    const auto auto_decision = cognitive_service.GetGovernanceDecision(
        auto_prepared.prepared->Decision());
    REQUIRE(auto_decision.Ok());
    REQUIRE(auto_decision.value.is_auto_approved);
    const auto calls_before_auto_approval = executor_calls;
    const auto auto_execution = auto_engine.ExecuteApproved(
        *auto_prepared.prepared, step_executor, verifier, ledger);
    REQUIRE(auto_execution.status == cognitive::NativeInteractionStatus::GovernanceBlocked);
    REQUIRE(executor_calls == calls_before_auto_approval);
    REQUIRE(CountEvent(auto_audit, "governance.execution_blocked") == 1);
    governance_service.SetRule(governance::DefaultGovernanceRule("execute-plan"));

    // The interpreter cannot broaden the original workspace scope.
    TestIntentInterpreter scope_interpreter;
    scope_interpreter.broaden_workspace = true;
    TestCapabilityDiscovery scope_discovery;
    TestCapabilityAuthorization scope_authorization;
    TestAuditSink scope_audit;
    cognitive::NativeInteractionEngine scope_engine(
        cognitive_service, scope_interpreter,
        scope_discovery, scope_authorization, scope_audit);
    const auto scope_rejected = scope_engine.Prepare(request);
    REQUIRE(scope_rejected.status == cognitive::NativeInteractionStatus::InvalidIntent);
    REQUIRE(scope_discovery.calls == 0);
    REQUIRE(scope_authorization.authorize_calls == 0);

    // Discovery alone is not permission: a denied authorization blocks the
    // sequence before a governance decision can be created.
    TestIntentInterpreter denied_interpreter;
    TestCapabilityDiscovery denied_discovery;
    TestCapabilityAuthorization denied_authorization;
    denied_authorization.status = cognitive::CapabilityAuthorizationStatus::Denied;
    TestAuditSink denied_audit;
    cognitive::NativeInteractionEngine denied_engine(
        cognitive_service, denied_interpreter,
        denied_discovery, denied_authorization, denied_audit);
    const auto denied = denied_engine.Prepare(request);
    REQUIRE(denied.status == cognitive::NativeInteractionStatus::CapabilityBlocked);
    REQUIRE(denied.capability_assessments.size() == 2);

    // Revocation after preparation is rechecked before dispatch.
    TestIntentInterpreter revoked_interpreter;
    TestCapabilityDiscovery revoked_discovery;
    TestCapabilityAuthorization revoked_authorization;
    TestAuditSink revoked_audit;
    cognitive::NativeInteractionEngine revoked_engine(
        cognitive_service, revoked_interpreter,
        revoked_discovery, revoked_authorization, revoked_audit);
    auto revoked_prepared = revoked_engine.Prepare(request);
    REQUIRE(revoked_prepared.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(revoked_prepared.prepared.has_value());
    REQUIRE(governance_service.Approve(
        owner, governance::GovernanceRole::Owner,
        revoked_prepared.prepared->Decision(), "Owner approved revocation test").Ok());
    revoked_authorization.revoked = true;
    const auto calls_before_revocation = executor_calls;
    const auto revoked_execution = revoked_engine.ExecuteApproved(
        *revoked_prepared.prepared, step_executor, verifier, ledger);
    REQUIRE(revoked_execution.status == cognitive::NativeInteractionStatus::ExecutionFailed);
    REQUIRE(executor_calls == calls_before_revocation);

    // If the pre-dispatch audit write fails, the executor is never called.
    TestIntentInterpreter audit_interpreter;
    TestCapabilityDiscovery audit_discovery;
    TestCapabilityAuthorization audit_authorization;
    TestAuditSink dispatch_audit;
    cognitive::NativeInteractionEngine audit_engine(
        cognitive_service, audit_interpreter,
        audit_discovery, audit_authorization, dispatch_audit);
    auto audit_prepared = audit_engine.Prepare(request);
    REQUIRE(audit_prepared.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(audit_prepared.prepared.has_value());
    REQUIRE(governance_service.Approve(
        owner, governance::GovernanceRole::Owner,
        audit_prepared.prepared->Decision(), "Owner approved audit-failure test").Ok());
    dispatch_audit.fail_event = "execution.dispatch_requested";
    const auto calls_before_audit_failure = executor_calls;
    const auto audit_blocked = audit_engine.ExecuteApproved(
        *audit_prepared.prepared, step_executor, verifier, ledger);
    REQUIRE(audit_blocked.status == cognitive::NativeInteractionStatus::AuditUnavailable);
    REQUIRE(executor_calls == calls_before_audit_failure);

    // A failed post-execution audit append is reported honestly: the operation
    // completed, but the overall interaction is not reported as fully complete.
    TestIntentInterpreter post_audit_interpreter;
    TestCapabilityDiscovery post_audit_discovery;
    TestCapabilityAuthorization post_audit_authorization;
    TestAuditSink post_audit;
    cognitive::NativeInteractionEngine post_audit_engine(
        cognitive_service, post_audit_interpreter,
        post_audit_discovery, post_audit_authorization, post_audit);
    auto post_audit_prepared = post_audit_engine.Prepare(request);
    REQUIRE(post_audit_prepared.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(post_audit_prepared.prepared.has_value());
    REQUIRE(governance_service.Approve(
        owner, governance::GovernanceRole::Owner,
        post_audit_prepared.prepared->Decision(), "Owner approved post-audit test").Ok());
    post_audit.fail_event = "execution.completed";
    const auto post_audit_result = post_audit_engine.ExecuteApproved(
        *post_audit_prepared.prepared, step_executor, verifier, ledger);
    REQUIRE(post_audit_result.status == cognitive::NativeInteractionStatus::AuditIncomplete);
    REQUIRE(post_audit_result.execution.has_value());
    REQUIRE(post_audit_result.execution->status == cognitive::ExecutionStatus::Completed);
    REQUIRE(!post_audit_result.audit_recorded);

    // Owner revocation invalidates a previously approved prepared interaction.
    TestIntentInterpreter owner_revoked_interpreter;
    TestCapabilityDiscovery owner_revoked_discovery;
    TestCapabilityAuthorization owner_revoked_authorization;
    TestAuditSink owner_revoked_audit;
    cognitive::NativeInteractionEngine owner_revoked_engine(
        cognitive_service, owner_revoked_interpreter,
        owner_revoked_discovery, owner_revoked_authorization, owner_revoked_audit);
    auto owner_revoked_prepared = owner_revoked_engine.Prepare(request);
    REQUIRE(owner_revoked_prepared.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(owner_revoked_prepared.prepared.has_value());
    REQUIRE(governance_service.Approve(
        owner, governance::GovernanceRole::Owner,
        owner_revoked_prepared.prepared->Decision(), "Owner approved then revoked").Ok());
    REQUIRE(governance_service.Revoke(
        owner, governance::GovernanceRole::Owner,
        owner_revoked_prepared.prepared->Decision(), "Owner revoked before dispatch").Ok());
    const auto calls_before_owner_revoke = executor_calls;
    const auto owner_revoked_result = owner_revoked_engine.ExecuteApproved(
        *owner_revoked_prepared.prepared, step_executor, verifier, ledger);
    REQUIRE(owner_revoked_result.status == cognitive::NativeInteractionStatus::ApprovalCancelled);
    REQUIRE(executor_calls == calls_before_owner_revoke);

    // If a durable ledger fails after an operation has been dispatched, the
    // composition layer reports an indeterminate outcome and never retries it.
    TestIntentInterpreter indeterminate_interpreter;
    TestCapabilityDiscovery indeterminate_discovery;
    TestCapabilityAuthorization indeterminate_authorization;
    TestAuditSink indeterminate_audit;
    cognitive::NativeInteractionEngine indeterminate_engine(
        cognitive_service, indeterminate_interpreter,
        indeterminate_discovery, indeterminate_authorization, indeterminate_audit);
    auto indeterminate_prepared = indeterminate_engine.Prepare(request);
    REQUIRE(indeterminate_prepared.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(indeterminate_prepared.prepared.has_value());
    REQUIRE(governance_service.Approve(
        owner, governance::GovernanceRole::Owner,
        indeterminate_prepared.prepared->Decision(), "Owner approved indeterminate test").Ok());
    ThrowingRecordLedger throwing_ledger;
    const auto calls_before_indeterminate = executor_calls;
    const auto indeterminate_result = indeterminate_engine.ExecuteApproved(
        *indeterminate_prepared.prepared, step_executor, verifier, throwing_ledger);
    REQUIRE(indeterminate_result.status == cognitive::NativeInteractionStatus::ExecutionIndeterminate);
    REQUIRE(executor_calls == calls_before_indeterminate + 1);
    REQUIRE(CountEvent(indeterminate_audit, "execution.indeterminate") == 1);
    REQUIRE(indeterminate_result.audit_recorded);

    // Executor exceptions are caught inside orchestration. The composition
    // boundary must still preserve the indeterminate side-effect status and
    // the durable replay claim must prevent a second dispatch.
    TestIntentInterpreter executor_exception_interpreter;
    TestCapabilityDiscovery executor_exception_discovery;
    TestCapabilityAuthorization executor_exception_authorization;
    TestAuditSink executor_exception_audit;
    cognitive::NativeInteractionEngine executor_exception_engine(
        cognitive_service, executor_exception_interpreter,
        executor_exception_discovery, executor_exception_authorization, executor_exception_audit);
    auto executor_exception_prepared = executor_exception_engine.Prepare(request);
    REQUIRE(executor_exception_prepared.status == cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(executor_exception_prepared.prepared.has_value());
    REQUIRE(governance_service.Approve(
        owner, governance::GovernanceRole::Owner,
        executor_exception_prepared.prepared->Decision(), "Owner approved executor exception test").Ok());
    std::size_t throwing_executor_calls = 0;
    cognitive::StepExecutor throwing_executor = [&](const cognitive::OrchestrationStep&)
        -> cognitive::StepExecutionReceipt {
        ++throwing_executor_calls;
        throw std::runtime_error("executor threw after dispatch invocation");
    };
    const auto executor_exception_result = executor_exception_engine.ExecuteApproved(
        *executor_exception_prepared.prepared, throwing_executor, verifier, ledger);
    REQUIRE(executor_exception_result.status == cognitive::NativeInteractionStatus::ExecutionIndeterminate);
    REQUIRE(executor_exception_result.execution.has_value());
    REQUIRE(executor_exception_result.execution->status == cognitive::ExecutionStatus::Indeterminate);
    REQUIRE(throwing_executor_calls == 1);
    REQUIRE(CountEvent(executor_exception_audit, "execution.indeterminate") == 1);
    const auto executor_exception_replay = executor_exception_engine.ExecuteApproved(
        *executor_exception_prepared.prepared, throwing_executor, verifier, ledger);
    REQUIRE(executor_exception_replay.status == cognitive::NativeInteractionStatus::ReplayBlocked);
    REQUIRE(throwing_executor_calls == 1);

    memory_engine.Close();
    governance_service.Close();
    std::filesystem::remove_all(root, ec);
    REQUIRE(!ec);
    std::cout << "native interaction composition, approval, verification, replay, and audit gates passed\n";
    return 0;
}
