#include "../../core/product/sovereign_host.hpp"
#include "../../core/product/adapter_registry_capability_discovery.hpp"
#include "../../core/product/execution_reconciliation_service.hpp"
#include "../../core/executor/sqlite_execution_replay_ledger.hpp"
#include "../../core/cognitive/native_interaction.hpp"

#include <atomic>
#include <barrier>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include <sqlite3.h>

namespace
{

#define REQUIRE(condition) do { \
    if (!(condition)) { \
        std::cerr << "REQUIRE failed at line " << __LINE__ << ": " #condition "\n"; \
        return 1; \
    } \
} while (false)

using sovereign::PrincipalId;
using sovereign::adapters::AdapterDescriptor;
using sovereign::adapters::AdapterError;
using sovereign::adapters::AdapterErrorCode;
using sovereign::adapters::AdapterEvidence;
using sovereign::adapters::AdapterHealthReport;
using sovereign::adapters::AdapterHealthState;
using sovereign::adapters::AdapterOperationContract;
using sovereign::adapters::AdapterOperationRequest;
using sovereign::adapters::AdapterReceipt;
using sovereign::adapters::AdapterOutcome;
using sovereign::adapters::AdapterDispatchState;
using sovereign::adapters::AdapterResult;
using sovereign::adapters::AdapterScope;
using sovereign::adapter_registry::AdapterDiscoveryQuery;
using sovereign::adapter_registry::AdapterTrustPinEvidenceRef;
using sovereign::adapter_registry::AdapterTrustReplacementEvidenceRef;
using sovereign::adapter_registry::AdapterTrustStateEvidenceRef;

std::uint64_t NowUnix()
{
    return static_cast<std::uint64_t>(std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::now()));
}

PrincipalId Principal(std::uint8_t seed)
{
    PrincipalId id;
    id.bytes[0] = seed;
    id.bytes[15] = static_cast<std::uint8_t>(seed ^ 0xa5U);
    return id;
}

AdapterDescriptor Descriptor(
    const std::string& adapter_id,
    const PrincipalId& principal,
    const std::string& resource_id,
    std::uint16_t minor = 0,
    std::uint64_t expires_at = 0)
{
    if (expires_at == 0)
        expires_at = NowUnix() + 3600;
    AdapterDescriptor descriptor;
    descriptor.adapter_id = adapter_id;
    descriptor.kind = sovereign::adapters::AdapterKind::HostPlatform;
    descriptor.version = {1, minor, 1, "fixture/1.0"};
    descriptor.operations = {
        AdapterOperationContract{
            "resource.read", sovereign::adapters::AdapterPermission::Read,
            false, true, "read"}
    };
    descriptor.scopes = {
        AdapterScope{
            sovereign::ToHex(principal.bytes), "workspace-alpha",
            "host", resource_id, "exact"}
    };
    descriptor.evidence = {
        AdapterEvidence{
            "fixture:descriptor:" + adapter_id,
            std::string(64, 'a'),
            "fixture://adapter-registry-test",
            NowUnix()}
    };
    descriptor.expires_at_unix_seconds = expires_at;
    descriptor.test_only = false;
    return descriptor;
}

class FixtureAdapter final : public sovereign::adapters::HostPlatformAdapter
{
public:
    explicit FixtureAdapter(
        AdapterDescriptor descriptor,
        AdapterHealthState health_state = AdapterHealthState::Healthy,
        bool dispatch_success = false)
        : descriptor_(std::move(descriptor)),
          health_state_(health_state),
          dispatch_success_(dispatch_success)
    {
    }

    AdapterDescriptor Describe() const override
    {
        return descriptor_;
    }

    AdapterHealthReport Health() const override
    {
        const auto observed_at = NowUnix() - 2;
        return {
            health_state_,
            observed_at,
            {AdapterEvidence{
                "fixture:health:" + descriptor_.adapter_id,
                std::string(64, 'b'),
                "fixture://adapter-health",
                observed_at}},
            "fixture adapter healthy"
        };
    }

    AdapterResult Invoke(const AdapterOperationRequest& request) override
    {
        if (!dispatch_success_)
            return std::unexpected(AdapterError{
                AdapterErrorCode::Unavailable,
                AdapterDispatchState::NotDispatched,
                false,
                "fixture adapter does not implement dispatch"});

        ++invoke_count_;
        {
            std::lock_guard lock(request_mutex_);
            last_request_ = request;
        }
        if (throw_on_invoke)
            throw std::runtime_error("fixture provider lost response after invocation began");
        const auto now = NowUnix();
        AdapterReceipt receipt;
        receipt.adapter_id = descriptor_.adapter_id;
        receipt.adapter_version = descriptor_.version;
        receipt.request_id = request.context.request_id;
        receipt.operation_id = request.context.operation_id;
        receipt.scope = request.context.scope;
        receipt.outcome = AdapterOutcome::Succeeded;
        receipt.dispatch_state = AdapterDispatchState::Dispatched;
        receipt.result_sha256 = std::string(64, 'c');
        receipt.evidence = {AdapterEvidence{
            "fixture:evidence:" + request.context.request_id,
            std::string(64, 'd'),
            "fixture://adapter-dispatch",
            now}};
        receipt.observed_at_unix_seconds = now;
        return receipt;
    }

    bool throw_on_invoke{false};

    void SetDescriptor(AdapterDescriptor descriptor)
    {
        descriptor_ = std::move(descriptor);
    }

    [[nodiscard]] std::size_t InvokeCount() const noexcept { return invoke_count_.load(); }
    [[nodiscard]] const std::optional<AdapterOperationRequest>& LastRequest() const noexcept
    {
        return last_request_;
    }

private:
    AdapterDescriptor descriptor_;
    AdapterHealthState health_state_;
    bool dispatch_success_{false};
    std::atomic<std::size_t> invoke_count_{0};
    mutable std::mutex request_mutex_;
    std::optional<AdapterOperationRequest> last_request_;
};

class FixtureCapabilityAuthorization final :
    public sovereign::cognitive::CapabilityAuthorizationProvider
{
public:
    bool permitted{true};
    mutable std::size_t authorize_count{0};
    std::string authorized_trust_ref{"trust-fixture"};
    mutable std::size_t revalidate_count{0};
    std::function<void(std::size_t)> on_revalidate;

    sovereign::cognitive::CapabilityAuthorizationResult Authorize(
        const PrincipalId&,
        const std::string&,
        const sovereign::cognitive::OperationRequirement&,
        const sovereign::cognitive::CapabilityCandidate&) const override
    {
        ++authorize_count;
        return {
            sovereign::cognitive::CapabilityAuthorizationStatus::Permitted,
            "capability-decision://fixture",
            "fixture authorization",
            "policy-fixture-v1",
            authorized_trust_ref,
            NowUnix() + 300};
    }

    sovereign::cognitive::CapabilityAuthorizationResult Revalidate(
        const PrincipalId&,
        const std::string&,
        const sovereign::cognitive::OperationRequirement&,
        const sovereign::cognitive::CapabilityCandidate&,
        const std::string& decision_ref,
        const std::string& policy_version,
        const std::string& trust_ref,
        std::uint64_t expires_at) const override
    {
        ++revalidate_count;
        if (on_revalidate)
            on_revalidate(revalidate_count);
        return {
            permitted
                ? sovereign::cognitive::CapabilityAuthorizationStatus::Permitted
                : sovereign::cognitive::CapabilityAuthorizationStatus::Denied,
            decision_ref,
            "fixture revalidation",
            policy_version,
            trust_ref,
            expires_at};
    }
};

class FixtureIntentInterpreter final : public sovereign::cognitive::IntentInterpreter
{
public:
    std::string capability_id{"host.read"};
    std::string operation_id{"resource.read"};

    sovereign::cognitive::IntentInterpretation Interpret(
        const sovereign::cognitive::NativeInteractionRequest& request) const override
    {
        sovereign::cognitive::IntentInterpretation result;
        result.status = sovereign::cognitive::IntentInterpretationStatus::Complete;
        result.detail = "fixture native adapter-dispatch intent";
        result.plan.intent.requester = request.requester;
        result.plan.intent.objective = request.objective;
        result.plan.intent.workspace_scope = request.workspace_scope;
        result.plan.intent.constraints = request.constraints;
        result.plan.intent.resource_scopes = request.resource_scopes;
        result.plan.intent.uncertainty = 0.05;
        result.plan.uncertainty = 0.05;

        sovereign::cognitive::OperationRequirement requirement;
        requirement.requirement_id = "native-host-read";
        requirement.capability_id = capability_id;
        requirement.operation_id = operation_id;
        requirement.workspace_scope = request.workspace_scope;
        requirement.resource_scopes = request.resource_scopes;
        requirement.risk = sovereign::cognitive::OperationRisk::ReadOnly;
        requirement.reversible = true;
        requirement.uncertainty = 0.05;
        result.plan.requirements = {requirement};
        return result;
    }
};

class FixtureCapabilityDiscovery final :
    public sovereign::cognitive::CapabilityDiscoveryProvider
{
public:
    std::vector<sovereign::cognitive::CapabilityCandidate> Discover(
        const sovereign::cognitive::OperationRequirement& requirement) const override
    {
        sovereign::cognitive::CapabilityCandidate candidate;
        candidate.candidate_id = "candidate-host-platform-a";
        candidate.provider_id = "host-platform-a";
        candidate.capability_id = requirement.capability_id;
        candidate.operation_id = requirement.operation_id;
        candidate.workspace_scope = requirement.workspace_scope;
        candidate.resource_scopes = requirement.resource_scopes;
        candidate.availability = sovereign::cognitive::CapabilityAvailability::Available;
        candidate.provenance = "fixture://native-adapter-discovery";
        candidate.evidence_refs = {"evidence://native-adapter-candidate"};
        candidate.constraints = "exact host resource scope";
        return {candidate};
    }
};

class FixtureInteractionAuditSink final :
    public sovereign::cognitive::InteractionAuditSink
{
public:
    std::vector<sovereign::cognitive::InteractionAuditEvent> events;
    bool Append(const sovereign::cognitive::InteractionAuditEvent& event) override
    {
        events.push_back(event);
        return true;
    }
};

class FixtureStepVerifier final : public sovereign::cognitive::StepVerifier
{
public:
    sovereign::cognitive::StepVerificationResult Verify(
        const sovereign::cognitive::OrchestrationStep&,
        const sovereign::cognitive::StepExecutionReceipt& receipt) const override
    {
        return {receipt.completed && !receipt.evidence_ref.empty(),
            "fixture independently inspected provider evidence", receipt.evidence_ref};
    }
};

class FixtureExecutionReconciliationInspector final :
    public sovereign::product::ExecutionReconciliationEvidenceInspector
{
public:
    sovereign::product::ExecutionReconciliationObservation observation;
    bool available{true};

    std::expected<
        sovereign::product::ExecutionReconciliationObservation,
        sovereign::product::ExecutionReconciliationError>
    Inspect(
        const sovereign::cognitive::ExecutionLedgerKey&,
        std::size_t,
        const sovereign::cognitive::ExecutionDispatchIntent& intent) const override
    {
        if (!available ||
            intent.state != sovereign::cognitive::ExecutionDispatchIntentState::Indeterminate)
            return std::unexpected(
                sovereign::product::ExecutionReconciliationError::EvidenceUnavailable);
        return observation;
    }
};


std::optional<sovereign::governance::DecisionId> Approve(
    sovereign::product::SovereignHost& host,
    const PrincipalId& requester,
    const PrincipalId& owner,
    const std::string& action,
    const std::string& evidence_ref)
{
    auto requested = host.Governance().RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator,
        action, "Approve exact adapter trust mutation", evidence_ref);
    if (!requested.Ok())
        return std::nullopt;
    if (!host.Governance().Approve(
            owner, sovereign::governance::GovernanceRole::Owner,
            requested.value, "Owner approved exact adapter trust mutation").Ok())
        return std::nullopt;
    return requested.value;
}

} // namespace

int main()
{
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "sovereign-adapter-registry-test";
    std::error_code ec;
    fs::remove_all(root, ec);

    sovereign::product::HostConfig config;
    config.data_root = root / "data";
    config.source_root = fs::current_path();
    sovereign::product::SovereignHost host(config);

    REQUIRE(host.Open());
    REQUIRE(host.AdapterTrustReady());
    REQUIRE(host.AdapterTrust() != nullptr);
    REQUIRE(host.AdapterTrustStore() != nullptr);
    REQUIRE(!host.Gate().Require("infrastructure.adapter.trust").allowed);

    const auto requester = Principal(0x11);
    const auto owner = Principal(0x22);
    auto descriptor_a = Descriptor("host-platform-a", requester, "host-01");
    auto descriptor_b = Descriptor("host-platform-b", requester, "host-01");
    descriptor_b.test_only = true;
    auto provider_a = std::make_shared<FixtureAdapter>(
        descriptor_a, AdapterHealthState::Healthy, true);
    auto provider_b = std::make_shared<FixtureAdapter>(descriptor_b);

    REQUIRE(host.RegisterAdapterProvider(provider_a));
    REQUIRE(host.RegisterAdapterProvider(provider_b));
    REQUIRE(!host.RegisterAdapterProvider(provider_a));

    const auto query = AdapterDiscoveryQuery{
        sovereign::adapters::AdapterKind::HostPlatform,
        descriptor_a.scopes.front(),
        "resource.read"};
    auto before_enrollment = host.DiscoverAdapters(query, NowUnix());
    REQUIRE(before_enrollment.size() == 2);
    REQUIRE(!before_enrollment[0].eligible);
    REQUIRE(!before_enrollment[1].eligible);

    sovereign::observability::MetricQuery adapter_metric_query;
    adapter_metric_query.source_id = "adapter_registry.discovery";
    const auto adapter_metrics = host.Metrics().Snapshot(adapter_metric_query);
    REQUIRE(adapter_metrics.size() == 5);
    std::size_t provider_eligibility_metrics = 0;
    std::size_t candidate_count_metrics = 0;
    std::size_t eligible_count_metrics = 0;
    std::size_t discovery_latency_metrics = 0;
    for (const auto& metric : adapter_metrics)
    {
        REQUIRE(metric.retention == sovereign::observability::MetricRetentionClass::Transient);
        REQUIRE(metric.workspace_id.empty());
        REQUIRE(metric.session_id.empty());
        if (metric.metric_id == "adapter.discovery.provider_eligible")
        {
            ++provider_eligibility_metrics;
            REQUIRE(metric.scope_type == sovereign::observability::MetricScopeType::Adapter);
            REQUIRE(metric.value == 0.0);
        }
        else if (metric.metric_id == "adapter.discovery.candidate_count")
        {
            ++candidate_count_metrics;
            REQUIRE(metric.value == 2.0);
        }
        else if (metric.metric_id == "adapter.discovery.eligible_count")
        {
            ++eligible_count_metrics;
            REQUIRE(metric.value == 0.0);
        }
        else if (metric.metric_id == "adapter.discovery.latency_ms")
            ++discovery_latency_metrics;
    }
    REQUIRE(provider_eligibility_metrics == 2);
    REQUIRE(candidate_count_metrics == 1);
    REQUIRE(eligible_count_metrics == 1);
    REQUIRE(discovery_latency_metrics == 1);

    const auto pin_a_evidence = AdapterTrustPinEvidenceRef(descriptor_a);
    auto pin_a = Approve(host, requester, owner,
        "sovereign.adapter.trust.pin", pin_a_evidence);
    REQUIRE(pin_a.has_value());

    REQUIRE(host.AdapterTrust()->PinDescriptor(
        requester, *pin_a, descriptor_a, NowUnix()).code ==
        AdapterErrorCode::CapabilityDenied);

    REQUIRE(host.Capabilities().SetLockState(
        "infrastructure.adapter.trust",
        sovereign::capability::CapabilityLockState::Unlocked).Ok());
    REQUIRE(host.Capabilities().SetEnabled(
        "infrastructure.adapter.trust", true).Ok());

    REQUIRE(host.AdapterTrust()->PinDescriptor(
        requester, *pin_a, descriptor_a, NowUnix()).Ok());

    // Core-owned dispatch revalidates the exact Owner decision, capability
    // authorization, provider descriptor/health/trust generation, and scope.
    const auto trusted_a = host.AdapterTrustStore()->Resolve("host-platform-a");
    REQUIRE(trusted_a.has_value());

    sovereign::cognitive::OperationRequirement dispatch_requirement;
    dispatch_requirement.requirement_id = "requirement-host-read";
    dispatch_requirement.capability_id = "host.read";
    dispatch_requirement.operation_id = "resource.read";
    dispatch_requirement.workspace_scope = "workspace-alpha";
    dispatch_requirement.resource_scopes = {
        sovereign::cognitive::IntentResourceScope{"host", "host-01", "exact"}};
    dispatch_requirement.risk = sovereign::cognitive::OperationRisk::ReadOnly;
    dispatch_requirement.reversible = true;
    dispatch_requirement.uncertainty = 0.05;

    sovereign::cognitive::CapabilityBinding dispatch_binding;
    dispatch_binding.requirement_id = dispatch_requirement.requirement_id;
    dispatch_binding.candidate_id = "candidate-host-platform-a";
    dispatch_binding.provider_id = "host-platform-a";
    dispatch_binding.capability_id = dispatch_requirement.capability_id;
    dispatch_binding.operation_id = dispatch_requirement.operation_id;
    dispatch_binding.workspace_scope = dispatch_requirement.workspace_scope;
    dispatch_binding.candidate_availability =
        sovereign::cognitive::CapabilityAvailability::Available;
    dispatch_binding.resource_scopes = dispatch_requirement.resource_scopes;
    dispatch_binding.provenance = "fixture://capability-discovery";
    dispatch_binding.evidence_refs = {"evidence://capability-candidate"};
    dispatch_binding.constraints = "exact-resource-only";
    dispatch_binding.authorization_decision_ref = "capability-decision://host-read/1";
    dispatch_binding.authorization_policy_version = "policy-fixture-v1";
    dispatch_binding.provider_trust_ref = trusted_a->trust_reference;
    dispatch_binding.authorization_expires_unix_seconds = NowUnix() + 600;

    sovereign::cognitive::ExecutionSequence dispatch_sequence;
    dispatch_sequence.id.bytes[0] = 0x51;
    dispatch_sequence.requester = requester;
    dispatch_sequence.goal = "read host resource host-01";
    dispatch_sequence.intent_plan_sha256 = "sha256:" + std::string(64, 'c');
    dispatch_sequence.created_unix_seconds = NowUnix();
    dispatch_sequence.operation_requirements = {dispatch_requirement};
    dispatch_sequence.capability_bindings = {dispatch_binding};

    sovereign::cognitive::OrchestrationStep dispatch_step;
    dispatch_step.action = "read";
    dispatch_step.detail = "read exact host resource";
    dispatch_step.requires_governance = true;
    dispatch_step.has_operation_requirement = true;
    dispatch_step.operation_requirement = dispatch_requirement;
    dispatch_step.candidate_id = dispatch_binding.candidate_id;
    dispatch_step.provider_id = dispatch_binding.provider_id;
    dispatch_step.authorization_decision_ref = dispatch_binding.authorization_decision_ref;
    dispatch_sequence.steps = {dispatch_step};
    dispatch_sequence.plan_sha256 =
        sovereign::cognitive::ComputeExecutionSequenceSha256(dispatch_sequence);
    REQUIRE(!dispatch_sequence.plan_sha256.empty());

    auto execute_requested = host.Governance().RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator,
        "execute-plan",
        "Execute typed intent plan: " + dispatch_sequence.plan_sha256,
        "plan://" + dispatch_sequence.plan_sha256);
    REQUIRE(execute_requested.Ok());
    REQUIRE(host.Governance().Approve(
        owner, sovereign::governance::GovernanceRole::Owner,
        execute_requested.value, "Owner approved exact typed plan").Ok());
    dispatch_sequence.decision_id = execute_requested.value.bytes;

    const auto dispatch_ledger_dir = root / "data" / "dispatch-ledger";
    fs::create_directories(dispatch_ledger_dir);
    fs::permissions(dispatch_ledger_dir, fs::perms::owner_all, fs::perm_options::replace);
    sovereign::executor::SqliteExecutionReplayLedger dispatch_ledger(
        (dispatch_ledger_dir / "dispatch-replay.sqlite3").string());
    REQUIRE(dispatch_ledger.Ready());
    sovereign::cognitive::ExecutionLedgerKey dispatch_key{
        dispatch_sequence.plan_sha256, dispatch_sequence.decision_id};
    REQUIRE(dispatch_ledger.Claim(dispatch_key, 1) ==
        sovereign::cognitive::ExecutionLedgerError::Ok);

    FixtureCapabilityAuthorization dispatch_authorization;
    const auto adapter_executor = host.CreateAdapterStepExecutor(
        dispatch_sequence, execute_requested.value,
        dispatch_authorization, dispatch_ledger);
    const auto dispatch_result = adapter_executor(dispatch_step);
    REQUIRE(dispatch_result.completed);
    REQUIRE(dispatch_result.dispatch_state ==
        sovereign::cognitive::StepDispatchState::Dispatched);
    REQUIRE(dispatch_result.evidence_ref.rfind("fixture:evidence:", 0) == 0);
    REQUIRE(provider_a->InvokeCount() == 1);
    REQUIRE(provider_a->LastRequest().has_value());

    const auto pending_dispatch = dispatch_ledger.Read(dispatch_key);
    REQUIRE(pending_dispatch.error == sovereign::cognitive::ExecutionLedgerError::Ok);
    REQUIRE(pending_dispatch.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Indeterminate);
    REQUIRE(pending_dispatch.record->dispatch_intent.has_value());
    REQUIRE(pending_dispatch.record->dispatch_intent->state ==
        sovereign::cognitive::ExecutionDispatchIntentState::Pending);
    REQUIRE(pending_dispatch.record->dispatch_intent->idempotency_key ==
        provider_a->LastRequest()->context.idempotency_key);
    REQUIRE(dispatch_ledger.RecordVerifiedStep(
        dispatch_key, 0, dispatch_result.evidence_ref,
        "independent verifier accepted adapter evidence") ==
        sovereign::cognitive::ExecutionLedgerError::Ok);
    REQUIRE(dispatch_ledger.Complete(dispatch_key) ==
        sovereign::cognitive::ExecutionLedgerError::Ok);
    const auto completed_dispatch = dispatch_ledger.Read(dispatch_key);
    REQUIRE(completed_dispatch.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Completed);

    // Exercise the actual NativeInteractionEngine execution pipeline with the
    // Core-owned StepExecutor factory and a separate independent StepVerifier.
    FixtureIntentInterpreter native_interpreter;
    sovereign::product::AdapterRegistryCapabilityDiscoveryProvider native_discovery(
        host, requester);
    FixtureCapabilityAuthorization native_authorization;
    native_authorization.authorized_trust_ref = trusted_a->trust_reference;
    FixtureInteractionAuditSink native_interaction_audit;
    sovereign::cognitive::NativeInteractionEngine native_engine(
        host.Cognitive(), native_interpreter, native_discovery,
        native_authorization, native_interaction_audit);
    sovereign::cognitive::NativeInteractionRequest native_request;
    native_request.requester = requester;
    native_request.objective = "read the declared host resource through native execution";
    native_request.workspace_scope = "workspace-alpha";
    native_request.resource_scopes = {
        {"host", "host-01", "exact"}};
    const auto native_prepared = native_engine.Prepare(native_request);
    REQUIRE(native_prepared.status ==
        sovereign::cognitive::NativeInteractionStatus::AwaitingOwnerApproval);
    REQUIRE(native_prepared.prepared.has_value());
    REQUIRE(native_prepared.prepared->CapabilityAssessment().Assessments().size() == 1);
    REQUIRE(native_prepared.prepared->CapabilityAssessment().Assessments().front().candidates.size() == 1);
    REQUIRE(native_prepared.prepared->CapabilityAssessment().Assessments().front().candidates.front().provider_id ==
        "host-platform-a");
    REQUIRE(native_authorization.authorize_count == 1);
    REQUIRE(host.Governance().Approve(
        owner, sovereign::governance::GovernanceRole::Owner,
        native_prepared.prepared->Decision(),
        "Owner approved native adapter dispatch integration test").Ok());
    const auto native_executor = host.CreateAdapterStepExecutor(
        native_prepared.prepared->Sequence(),
        native_prepared.prepared->Decision(),
        native_authorization, dispatch_ledger);
    FixtureStepVerifier native_verifier;
    const auto native_outcome = native_engine.ExecuteApproved(
        *native_prepared.prepared, native_executor, native_verifier, dispatch_ledger);
    REQUIRE(native_outcome.status ==
        sovereign::cognitive::NativeInteractionStatus::Completed);
    REQUIRE(provider_a->InvokeCount() == 2);
    const sovereign::cognitive::ExecutionLedgerKey native_execution_key{
        native_prepared.prepared->Sequence().plan_sha256,
        native_prepared.prepared->Sequence().decision_id};
    const auto native_execution_record = dispatch_ledger.Read(native_execution_key);
    REQUIRE(native_execution_record.record.has_value());
    REQUIRE(native_execution_record.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Completed);
    REQUIRE(!native_interaction_audit.events.empty());

    // Native capability discovery is backed by the Core-owned adapter registry.
    // A workspace-runtime request must not fall back to an available host
    // provider when no trusted workspace-runtime provider is registered.
    FixtureIntentInterpreter unsupported_workspace_interpreter;
    unsupported_workspace_interpreter.capability_id = "workspace.runtime.create";
    unsupported_workspace_interpreter.operation_id = "runtime.create";
    sovereign::product::AdapterRegistryCapabilityDiscoveryProvider
        unsupported_workspace_discovery(host, requester);
    FixtureCapabilityAuthorization unsupported_workspace_authorization;
    FixtureInteractionAuditSink unsupported_workspace_audit;
    sovereign::cognitive::NativeInteractionEngine unsupported_workspace_engine(
        host.Cognitive(), unsupported_workspace_interpreter,
        unsupported_workspace_discovery, unsupported_workspace_authorization,
        unsupported_workspace_audit);
    auto unsupported_workspace_request = native_request;
    unsupported_workspace_request.objective =
        "create a workspace runtime on an unsupported provider substrate";
    unsupported_workspace_request.resource_scopes = {
        {"workspace", "workspace-alpha", "exact"}};
    const auto unsupported_workspace =
        unsupported_workspace_engine.Prepare(unsupported_workspace_request);
    REQUIRE(unsupported_workspace.status ==
        sovereign::cognitive::NativeInteractionStatus::CapabilityBlocked);
    REQUIRE(!unsupported_workspace.prepared.has_value());
    REQUIRE(unsupported_workspace_authorization.authorize_count == 0);
    REQUIRE(provider_a->InvokeCount() == 2);
    REQUIRE(!unsupported_workspace_audit.events.empty());
    REQUIRE(unsupported_workspace_audit.events.back().event_type ==
        "capabilities.blocked");
    REQUIRE(unsupported_workspace_audit.events.back().outcome == "provider_unavailable");
    REQUIRE(unsupported_workspace_audit.events.back().detail.find(
        "no eligible provider discovered for exact capability") != std::string::npos);
    REQUIRE(unsupported_workspace.capability_assessments.size() == 1);
    REQUIRE(unsupported_workspace.capability_assessments.front().candidates.empty());
    REQUIRE(unsupported_workspace.capability_assessments.front().authorization.status ==
        sovereign::cognitive::CapabilityAuthorizationStatus::Unavailable);

    // A provider that covers only one of two requested resources is not a
    // valid candidate for the whole operation. Discovery must not partially
    // satisfy the request or invoke the provider for the first resource only.
    FixtureIntentInterpreter partial_scope_interpreter;
    sovereign::product::AdapterRegistryCapabilityDiscoveryProvider partial_scope_discovery(
        host, requester);
    FixtureCapabilityAuthorization partial_scope_authorization;
    FixtureInteractionAuditSink partial_scope_audit;
    sovereign::cognitive::NativeInteractionEngine partial_scope_engine(
        host.Cognitive(), partial_scope_interpreter, partial_scope_discovery,
        partial_scope_authorization, partial_scope_audit);
    auto partial_scope_request = native_request;
    partial_scope_request.objective =
        "read two host resources when the trusted adapter covers only one";
    partial_scope_request.resource_scopes = {
        {"host", "host-01", "exact"},
        {"host", "host-02", "exact"}};
    const auto partial_scope = partial_scope_engine.Prepare(partial_scope_request);
    REQUIRE(partial_scope.status ==
        sovereign::cognitive::NativeInteractionStatus::CapabilityBlocked);
    REQUIRE(!partial_scope.prepared.has_value());
    REQUIRE(partial_scope_authorization.authorize_count == 0);
    REQUIRE(provider_a->InvokeCount() == 2);
    REQUIRE(partial_scope.capability_assessments.size() == 1);
    REQUIRE(partial_scope.capability_assessments.front().candidates.empty());
    REQUIRE(partial_scope.detail.find(
        "no eligible provider discovered for exact capability") != std::string::npos);
    REQUIRE(!partial_scope_audit.events.empty());
    REQUIRE(partial_scope_audit.events.back().outcome == "provider_unavailable");

    // Unknown capability namespaces are not mapped to a convenient host
    // adapter. They fail closed before authorization or provider invocation.
    FixtureIntentInterpreter unknown_namespace_interpreter;
    unknown_namespace_interpreter.capability_id = "otheros.read";
    unknown_namespace_interpreter.operation_id = "resource.read";
    sovereign::product::AdapterRegistryCapabilityDiscoveryProvider unknown_namespace_discovery(
        host, requester);
    FixtureCapabilityAuthorization unknown_namespace_authorization;
    FixtureInteractionAuditSink unknown_namespace_audit;
    sovereign::cognitive::NativeInteractionEngine unknown_namespace_engine(
        host.Cognitive(), unknown_namespace_interpreter, unknown_namespace_discovery,
        unknown_namespace_authorization, unknown_namespace_audit);
    auto unknown_namespace_request = native_request;
    unknown_namespace_request.objective =
        "read a resource through an unknown operating-system capability namespace";
    const auto unknown_namespace = unknown_namespace_engine.Prepare(unknown_namespace_request);
    REQUIRE(unknown_namespace.status ==
        sovereign::cognitive::NativeInteractionStatus::CapabilityBlocked);
    REQUIRE(!unknown_namespace.prepared.has_value());
    REQUIRE(unknown_namespace_authorization.authorize_count == 0);
    REQUIRE(provider_a->InvokeCount() == 2);
    REQUIRE(unknown_namespace.capability_assessments.size() == 1);
    REQUIRE(unknown_namespace.capability_assessments.front().candidates.empty());
    REQUIRE(!unknown_namespace_audit.events.empty());
    REQUIRE(unknown_namespace_audit.events.back().outcome == "provider_unavailable");

    // Two independent SQLite handles racing the same dispatch identity must
    // produce exactly one provider invocation. The durable dispatch-intent
    // transaction, not an in-process mutex, is the serialization boundary.
    auto race_sequence = dispatch_sequence;
    race_sequence.id.bytes[0] = 0x55;
    race_sequence.goal = "concurrent duplicate host read";
    race_sequence.intent_plan_sha256 = "sha256:" + std::string(64, '2');
    race_sequence.plan_sha256 =
        sovereign::cognitive::ComputeExecutionSequenceSha256(race_sequence);
    auto race_requested = host.Governance().RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator,
        "execute-plan",
        "Execute typed intent plan: " + race_sequence.plan_sha256,
        "plan://" + race_sequence.plan_sha256);
    REQUIRE(race_requested.Ok());
    REQUIRE(host.Governance().Approve(
        owner, sovereign::governance::GovernanceRole::Owner,
        race_requested.value, "Owner approved concurrent dispatch race test").Ok());
    race_sequence.decision_id = race_requested.value.bytes;
    const sovereign::cognitive::ExecutionLedgerKey race_key{
        race_sequence.plan_sha256, race_sequence.decision_id};
    sovereign::executor::SqliteExecutionReplayLedger race_ledger_a(
        (dispatch_ledger_dir / "dispatch-replay.sqlite3").string());
    sovereign::executor::SqliteExecutionReplayLedger race_ledger_b(
        (dispatch_ledger_dir / "dispatch-replay.sqlite3").string());
    REQUIRE(race_ledger_a.Ready());
    REQUIRE(race_ledger_b.Ready());
    REQUIRE(race_ledger_a.Claim(race_key, 1) ==
        sovereign::cognitive::ExecutionLedgerError::Ok);
    FixtureCapabilityAuthorization race_authorization_a;
    FixtureCapabilityAuthorization race_authorization_b;
    std::barrier race_start(3);
    sovereign::cognitive::StepExecutionReceipt race_result_a;
    sovereign::cognitive::StepExecutionReceipt race_result_b;
    std::thread race_one([&] {
        race_start.arrive_and_wait();
        race_result_a = host.DispatchAdapterStep(
            race_sequence, race_requested.value, race_sequence.steps.front(),
            race_authorization_a, race_ledger_a);
    });
    std::thread race_two([&] {
        race_start.arrive_and_wait();
        race_result_b = host.DispatchAdapterStep(
            race_sequence, race_requested.value, race_sequence.steps.front(),
            race_authorization_b, race_ledger_b);
    });
    race_start.arrive_and_wait();
    race_one.join();
    race_two.join();
    const auto race_successes =
        static_cast<unsigned>(race_result_a.completed) +
        static_cast<unsigned>(race_result_b.completed);
    REQUIRE(race_successes == 1);
    const auto race_loser_state = race_result_a.completed
        ? race_result_b.dispatch_state : race_result_a.dispatch_state;
    REQUIRE(race_loser_state == sovereign::cognitive::StepDispatchState::NotDispatched);
    REQUIRE(provider_a->InvokeCount() == 3);
    const auto race_record = race_ledger_a.Read(race_key);
    REQUIRE(race_record.error == sovereign::cognitive::ExecutionLedgerError::Ok);
    REQUIRE(race_record.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Indeterminate);
    REQUIRE(race_record.record->dispatch_intent.has_value());
    REQUIRE(race_record.record->dispatch_intent->state ==
        sovereign::cognitive::ExecutionDispatchIntentState::Pending);

    // A provider exception after Invoke begins is an unknown side-effect state.
    // The durable dispatch intent survives and cannot be blindly replayed.
    provider_a->throw_on_invoke = true;
    auto uncertain_sequence = dispatch_sequence;
    uncertain_sequence.id.bytes[0] = 0x53;
    uncertain_sequence.goal = "uncertain host read";
    uncertain_sequence.intent_plan_sha256 = "sha256:" + std::string(64, 'e');
    uncertain_sequence.plan_sha256 =
        sovereign::cognitive::ComputeExecutionSequenceSha256(uncertain_sequence);
    auto uncertain_requested = host.Governance().RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator,
        "execute-plan",
        "Execute typed intent plan: " + uncertain_sequence.plan_sha256,
        "plan://" + uncertain_sequence.plan_sha256);
    REQUIRE(uncertain_requested.Ok());
    REQUIRE(host.Governance().Approve(
        owner, sovereign::governance::GovernanceRole::Owner,
        uncertain_requested.value, "Owner approved uncertain-outcome plan").Ok());
    uncertain_sequence.decision_id = uncertain_requested.value.bytes;
    sovereign::cognitive::ExecutionLedgerKey uncertain_key{
        uncertain_sequence.plan_sha256, uncertain_sequence.decision_id};
    REQUIRE(dispatch_ledger.Claim(uncertain_key, 1) ==
        sovereign::cognitive::ExecutionLedgerError::Ok);
    FixtureCapabilityAuthorization uncertain_authorization;
    const auto uncertain_result = host.DispatchAdapterStep(
        uncertain_sequence, uncertain_requested.value,
        uncertain_sequence.steps.front(), uncertain_authorization, dispatch_ledger);
    REQUIRE(!uncertain_result.completed);
    REQUIRE(uncertain_result.dispatch_state ==
        sovereign::cognitive::StepDispatchState::Unknown);
    REQUIRE(provider_a->InvokeCount() == 4);
    auto uncertain_pending = dispatch_ledger.Read(uncertain_key);
    REQUIRE(uncertain_pending.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Indeterminate);
    REQUIRE(uncertain_pending.record->dispatch_intent.has_value());
    REQUIRE(uncertain_pending.record->dispatch_intent->state ==
        sovereign::cognitive::ExecutionDispatchIntentState::Pending);
    REQUIRE(dispatch_ledger.MarkIndeterminate(
        uncertain_key, 0, "provider_invocation_outcome_unknown") ==
        sovereign::cognitive::ExecutionLedgerError::Ok);
    auto uncertain_marked = dispatch_ledger.Read(uncertain_key);
    REQUIRE(uncertain_marked.record->dispatch_intent->state ==
        sovereign::cognitive::ExecutionDispatchIntentState::Indeterminate);
    // Simulate a Core process restart: close the original SQLite ledger and
    // recover the same indeterminate dispatch through a fresh durable handle.
    dispatch_ledger.Close();
    sovereign::executor::SqliteExecutionReplayLedger recovered_dispatch_ledger(
        (dispatch_ledger_dir / "dispatch-replay.sqlite3").string());
    REQUIRE(recovered_dispatch_ledger.Ready());
    auto recovered_uncertain = recovered_dispatch_ledger.Read(uncertain_key);
    REQUIRE(recovered_uncertain.error == sovereign::cognitive::ExecutionLedgerError::Ok);
    REQUIRE(recovered_uncertain.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Indeterminate);
    REQUIRE(recovered_uncertain.record->dispatch_intent->state ==
        sovereign::cognitive::ExecutionDispatchIntentState::Indeterminate);
    REQUIRE(recovered_dispatch_ledger.Claim(uncertain_key, 1) ==
        sovereign::cognitive::ExecutionLedgerError::AlreadyClaimed);
    FixtureExecutionReconciliationInspector reconciliation_inspector;
    reconciliation_inspector.observation = {
        sovereign::cognitive::ExecutionIndeterminateResolution::OperationNotCompleted,
        "evidence://provider-independent-no-effect",
        std::string(64, 'e'),
        "fixture://independent-state-inspection",
        NowUnix(),
        "independent inspection found no completed operation"};
    // The composition root owns reconciliation and its governance/audit dependencies.
    const auto reconciliation_preparation = host.PrepareExecutionReconciliation(
        uncertain_key, 0, recovered_dispatch_ledger, reconciliation_inspector);
    REQUIRE(reconciliation_preparation.Ok());
    auto reconciliation_requested = host.Governance().RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator,
        "execution.reconcile",
        reconciliation_preparation.decision_summary,
        reconciliation_preparation.observation.evidence_ref);
    REQUIRE(reconciliation_requested.Ok());
    REQUIRE(host.Governance().Approve(
        owner, sovereign::governance::GovernanceRole::Owner,
        reconciliation_requested.value,
        "Owner approved exact evidence-bound execution reconciliation").Ok());
    REQUIRE(host.ReconcileExecution(
        requester, reconciliation_requested.value, uncertain_key, 0,
        recovered_dispatch_ledger, reconciliation_inspector) ==
        sovereign::product::ExecutionReconciliationError::OwnerApprovalRequired);
    reconciliation_inspector.observation.evidence_sha256 = std::string(64, 'f');
    REQUIRE(host.ReconcileExecution(
        owner, reconciliation_requested.value, uncertain_key, 0,
        recovered_dispatch_ledger, reconciliation_inspector) ==
        sovereign::product::ExecutionReconciliationError::OwnerDecisionMismatch);
    auto uncertain_still_pending = recovered_dispatch_ledger.Read(uncertain_key);
    REQUIRE(uncertain_still_pending.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Indeterminate);
    reconciliation_inspector.observation.evidence_sha256 = std::string(64, 'e');
    REQUIRE(host.ReconcileExecution(
        owner, reconciliation_requested.value, uncertain_key, 0,
        recovered_dispatch_ledger, reconciliation_inspector) ==
        sovereign::product::ExecutionReconciliationError::Ok);
    auto uncertain_reconciled = recovered_dispatch_ledger.Read(uncertain_key);
    REQUIRE(uncertain_reconciled.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Failed);
    REQUIRE(uncertain_reconciled.record->dispatch_intent->state ==
        sovereign::cognitive::ExecutionDispatchIntentState::ReconciledNotCompleted);
    REQUIRE(uncertain_reconciled.record->reconciliation_evidence_ref ==
        reconciliation_preparation.observation.evidence_ref);
    REQUIRE(uncertain_reconciled.record->reconciliation_detail.find(
        reconciliation_preparation.observation.evidence_sha256) != std::string::npos);
    REQUIRE(recovered_dispatch_ledger.Claim(uncertain_key, 1) ==
        sovereign::cognitive::ExecutionLedgerError::AlreadyClaimed);

    // A fresh capability denial blocks before provider invocation and before a
    // dispatch-intent marker is persisted.
    auto denied_sequence = dispatch_sequence;
    denied_sequence.id.bytes[0] = 0x52;
    denied_sequence.goal = "denied host read";
    denied_sequence.intent_plan_sha256 = "sha256:" + std::string(64, 'f');
    denied_sequence.plan_sha256 =
        sovereign::cognitive::ComputeExecutionSequenceSha256(denied_sequence);
    auto denied_requested = host.Governance().RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator,
        "execute-plan",
        "Execute typed intent plan: " + denied_sequence.plan_sha256,
        "plan://" + denied_sequence.plan_sha256);
    REQUIRE(denied_requested.Ok());
    REQUIRE(host.Governance().Approve(
        owner, sovereign::governance::GovernanceRole::Owner,
        denied_requested.value, "Owner approved exact denial-path plan").Ok());
    denied_sequence.decision_id = denied_requested.value.bytes;
    sovereign::cognitive::ExecutionLedgerKey denied_key{
        denied_sequence.plan_sha256, denied_sequence.decision_id};
    REQUIRE(recovered_dispatch_ledger.Claim(denied_key, 1) ==
        sovereign::cognitive::ExecutionLedgerError::Ok);
    FixtureCapabilityAuthorization denied_authorization;
    denied_authorization.permitted = false;
    const auto denied_result = host.DispatchAdapterStep(
        denied_sequence, denied_requested.value, denied_sequence.steps.front(),
        denied_authorization, recovered_dispatch_ledger);
    REQUIRE(!denied_result.completed);
    REQUIRE(denied_result.dispatch_state ==
        sovereign::cognitive::StepDispatchState::NotDispatched);
    REQUIRE(provider_a->InvokeCount() == 4);
    const auto denied_state = recovered_dispatch_ledger.Read(denied_key);
    REQUIRE(denied_state.record->state ==
        sovereign::cognitive::ExecutionLedgerState::InProgress);
    REQUIRE(!denied_state.record->dispatch_intent.has_value());
    REQUIRE(recovered_dispatch_ledger.Fail(denied_key, "capability_authorization_denied") ==
        sovereign::cognitive::ExecutionLedgerError::Ok);

    // The provider descriptor can change while the second (last-moment)
    // capability revalidation runs. The dispatch boundary must re-read the
    // descriptor and trust generation after authorization, before Invoke.
    auto changed_sequence = dispatch_sequence;
    changed_sequence.id.bytes[0] = 0x54;
    changed_sequence.goal = "provider descriptor changed during authorization";
    changed_sequence.intent_plan_sha256 = "sha256:" + std::string(64, '1');
    changed_sequence.plan_sha256 =
        sovereign::cognitive::ComputeExecutionSequenceSha256(changed_sequence);
    auto changed_requested = host.Governance().RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator,
        "execute-plan",
        "Execute typed intent plan: " + changed_sequence.plan_sha256,
        "plan://" + changed_sequence.plan_sha256);
    REQUIRE(changed_requested.Ok());
    REQUIRE(host.Governance().Approve(
        owner, sovereign::governance::GovernanceRole::Owner,
        changed_requested.value, "Owner approved descriptor-change test plan").Ok());
    changed_sequence.decision_id = changed_requested.value.bytes;
    sovereign::cognitive::ExecutionLedgerKey changed_key{
        changed_sequence.plan_sha256, changed_sequence.decision_id};
    REQUIRE(recovered_dispatch_ledger.Claim(changed_key, 1) ==
        sovereign::cognitive::ExecutionLedgerError::Ok);
    FixtureCapabilityAuthorization changed_authorization;
    auto changed_descriptor = descriptor_a;
    changed_descriptor.version.contract_minor += 1;
    changed_authorization.on_revalidate = [&](std::size_t call) {
        if (call == 2)
            provider_a->SetDescriptor(changed_descriptor);
    };
    const auto changed_result = host.DispatchAdapterStep(
        changed_sequence, changed_requested.value, changed_sequence.steps.front(),
        changed_authorization,
        recovered_dispatch_ledger);
    REQUIRE(!changed_result.completed);
    REQUIRE(changed_result.dispatch_state ==
        sovereign::cognitive::StepDispatchState::NotDispatched);
    REQUIRE(provider_a->InvokeCount() == 4);
    auto changed_pending = recovered_dispatch_ledger.Read(changed_key);
    REQUIRE(changed_pending.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Indeterminate);
    REQUIRE(changed_pending.record->dispatch_intent.has_value());
    REQUIRE(recovered_dispatch_ledger.Fail(
        changed_key, "provider_descriptor_changed_before_invoke") ==
        sovereign::cognitive::ExecutionLedgerError::Ok);
    auto changed_failed = recovered_dispatch_ledger.Read(changed_key);
    REQUIRE(changed_failed.record->state ==
        sovereign::cognitive::ExecutionLedgerState::Failed);
    REQUIRE(!changed_failed.record->dispatch_intent.has_value());
    provider_a->SetDescriptor(descriptor_a);

    const auto pin_b_evidence = AdapterTrustPinEvidenceRef(descriptor_b);
    auto pin_b = Approve(host, requester, owner,
        "sovereign.adapter.trust.pin", pin_b_evidence);
    REQUIRE(pin_b.has_value());
    REQUIRE(host.AdapterTrust()->PinDescriptor(
        requester, *pin_b, descriptor_b, NowUnix()).Ok());

    auto records = host.AdapterTrustStore()->List();
    REQUIRE(records.has_value());
    REQUIRE(records->size() == 2);

    auto candidates = host.DiscoverAdapters(query, NowUnix());
    REQUIRE(candidates.size() == 2);
    REQUIRE(candidates[0].eligible);
    REQUIRE(!candidates[1].eligible);
    REQUIRE(candidates[1].reason.code == AdapterErrorCode::Untrusted);
    auto selected_default = host.SelectAdapter(query, NowUnix());
    REQUIRE(selected_default.has_value());
    REQUIRE(selected_default.value() == provider_a);
    auto ambiguous = host.SelectAdapter(query, NowUnix(), true);
    REQUIRE(!ambiguous.has_value());
    REQUIRE(ambiguous.error().code == AdapterErrorCode::AmbiguousProvider);

    auto wrong_scope_query = query;
    wrong_scope_query.scope.resource_id = "host-02";
    const auto wrong_scope = host.DiscoverAdapters(wrong_scope_query, NowUnix(), true);
    REQUIRE(wrong_scope.size() == 2);
    REQUIRE(!wrong_scope[0].eligible);
    REQUIRE(wrong_scope[0].reason.code == AdapterErrorCode::ScopeMismatch);

    auto unsupported_query = query;
    unsupported_query.operation_id = "resource.execute";
    const auto unsupported = host.DiscoverAdapters(unsupported_query, NowUnix(), true);
    REQUIRE(unsupported.size() == 2);
    REQUIRE(!unsupported[0].eligible);
    REQUIRE(unsupported[0].reason.code == AdapterErrorCode::UnsupportedOperation);

    host.UnregisterAdapterProvider("host-platform-a");
    auto degraded_provider = std::make_shared<FixtureAdapter>(
        descriptor_a, AdapterHealthState::Degraded);
    REQUIRE(host.RegisterAdapterProvider(degraded_provider));
    const auto degraded = host.DiscoverAdapters(query, NowUnix(), true);
    REQUIRE(degraded.size() == 2);
    REQUIRE(!degraded[0].eligible);
    REQUIRE(degraded[0].reason.code == AdapterErrorCode::Unavailable);
    REQUIRE(degraded[1].eligible);
    host.UnregisterAdapterProvider("host-platform-a");
    REQUIRE(host.RegisterAdapterProvider(provider_a));

    const auto expired = host.DiscoverAdapters(query, NowUnix() + 10000, true);
    REQUIRE(expired.size() == 2);
    REQUIRE(!expired[0].eligible);
    REQUIRE(!expired[1].eligible);

    const auto digest_a_v1 =
        sovereign::adapters::ComputeAdapterDescriptorSha256(descriptor_a);
    auto suspend_a = Approve(host, requester, owner,
        "sovereign.adapter.trust.suspend",
        AdapterTrustStateEvidenceRef("host-platform-a", 1, digest_a_v1,
            sovereign::adapters::AdapterRevocationState::Suspended));
    REQUIRE(suspend_a.has_value());
    REQUIRE(host.AdapterTrust()->Suspend(
        requester, *suspend_a, "host-platform-a", digest_a_v1, NowUnix()).Ok());

    auto after_suspend = host.DiscoverAdapters(query, NowUnix(), true);
    REQUIRE(after_suspend.size() == 2);
    REQUIRE(!after_suspend[0].eligible);
    REQUIRE(after_suspend[1].eligible);
    auto unique_b = host.SelectAdapter(query, NowUnix(), true);
    REQUIRE(unique_b.has_value());
    REQUIRE(unique_b.value() == provider_b);

    auto reinstate_a = Approve(host, requester, owner,
        "sovereign.adapter.trust.reinstate",
        AdapterTrustStateEvidenceRef("host-platform-a", 2, digest_a_v1,
            sovereign::adapters::AdapterRevocationState::Active));
    REQUIRE(reinstate_a.has_value());
    REQUIRE(host.AdapterTrust()->Reinstate(
        requester, *reinstate_a, "host-platform-a", digest_a_v1, NowUnix()).Ok());

    auto replacement_a = Descriptor(
        "host-platform-a", requester, "host-01", 1, NowUnix() + 7200);
    replacement_a.evidence.front().sha256 = std::string(64, 'c');
    replacement_a.evidence.front().observed_at_unix_seconds = NowUnix();
    const auto replacement_digest =
        sovereign::adapters::ComputeAdapterDescriptorSha256(replacement_a);
    auto replace_a = Approve(host, requester, owner,
        "sovereign.adapter.trust.replace",
        AdapterTrustReplacementEvidenceRef(
            "host-platform-a", 3, digest_a_v1, replacement_a));
    REQUIRE(replace_a.has_value());
    REQUIRE(host.AdapterTrust()->ReplaceDescriptor(
        requester, *replace_a, "host-platform-a", digest_a_v1,
        replacement_a, NowUnix()).Ok());
    REQUIRE(host.UnregisterAdapterProvider("host-platform-a"));
    provider_a = std::make_shared<FixtureAdapter>(replacement_a);
    REQUIRE(host.RegisterAdapterProvider(provider_a));

    REQUIRE(host.AdapterTrust()->Suspend(
        requester, *suspend_a, "host-platform-a", digest_a_v1, NowUnix()).code ==
        AdapterErrorCode::Stale);

    auto revoke_b = Approve(host, requester, owner,
        "sovereign.adapter.trust.revoke",
        AdapterTrustStateEvidenceRef("host-platform-b", 1,
            sovereign::adapters::ComputeAdapterDescriptorSha256(descriptor_b),
            sovereign::adapters::AdapterRevocationState::Revoked));
    REQUIRE(revoke_b.has_value());
    REQUIRE(host.AdapterTrust()->Revoke(
        requester, *revoke_b, "host-platform-b",
        sovereign::adapters::ComputeAdapterDescriptorSha256(descriptor_b),
        NowUnix()).Ok());

    auto select_a = host.SelectAdapter(query, NowUnix());
    REQUIRE(select_a.has_value());
    REQUIRE(select_a.value() == provider_a);

    auto revoke_a = Approve(host, requester, owner,
        "sovereign.adapter.trust.revoke",
        AdapterTrustStateEvidenceRef("host-platform-a", 4, replacement_digest,
            sovereign::adapters::AdapterRevocationState::Revoked));
    REQUIRE(revoke_a.has_value());
    REQUIRE(host.AdapterTrust()->Revoke(
        requester, *revoke_a, "host-platform-a", replacement_digest, NowUnix()).Ok());

    auto none_left = host.SelectAdapter(query, NowUnix());
    REQUIRE(!none_left.has_value());

    auto forbidden_reinstate = host.AdapterTrust()->Reinstate(
        requester, *reinstate_a, "host-platform-a", replacement_digest, NowUnix());
    REQUIRE(forbidden_reinstate.code == AdapterErrorCode::Conflict);

    auto history = host.AdapterTrustStore()->History("host-platform-a");
    REQUIRE(history.has_value());
    REQUIRE(history->size() == 5);
    REQUIRE(history->front().action == "enrolled");
    REQUIRE(history->back().action == "revoked");
    // Two Owner-approved replacements race against the same generation. Exactly
    // one may commit; the other must observe a stale/CAS conflict.
    auto descriptor_c = Descriptor("host-platform-c", requester, "host-01");
    auto pin_c = Approve(host, requester, owner, "sovereign.adapter.trust.pin",
        AdapterTrustPinEvidenceRef(descriptor_c));
    REQUIRE(pin_c.has_value());
    REQUIRE(host.AdapterTrust()->PinDescriptor(requester, *pin_c, descriptor_c, NowUnix()).Ok());
    const auto digest_c = sovereign::adapters::ComputeAdapterDescriptorSha256(descriptor_c);
    auto replacement_c1 = Descriptor("host-platform-c", requester, "host-01", 1, NowUnix() + 7200);
    auto replacement_c2 = Descriptor("host-platform-c", requester, "host-01", 2, NowUnix() + 7200);
    auto decision_c1 = Approve(host, requester, owner, "sovereign.adapter.trust.replace",
        AdapterTrustReplacementEvidenceRef("host-platform-c", 1, digest_c, replacement_c1));
    auto decision_c2 = Approve(host, requester, owner, "sovereign.adapter.trust.replace",
        AdapterTrustReplacementEvidenceRef("host-platform-c", 1, digest_c, replacement_c2));
    REQUIRE(decision_c1.has_value());
    REQUIRE(decision_c2.has_value());
    std::atomic<bool> start_race{false};
    std::optional<AdapterError> race_result1;
    std::optional<AdapterError> race_result2;
    std::thread race1([&] {
        while (!start_race.load(std::memory_order_acquire)) std::this_thread::yield();
        race_result1 = host.AdapterTrust()->ReplaceDescriptor(requester, *decision_c1,
            "host-platform-c", digest_c, replacement_c1, NowUnix());
    });
    std::thread race2([&] {
        while (!start_race.load(std::memory_order_acquire)) std::this_thread::yield();
        race_result2 = host.AdapterTrust()->ReplaceDescriptor(requester, *decision_c2,
            "host-platform-c", digest_c, replacement_c2, NowUnix());
    });
    start_race.store(true, std::memory_order_release);
    race1.join();
    race2.join();
    REQUIRE(race_result1.has_value());
    REQUIRE(race_result2.has_value());
    REQUIRE(static_cast<int>(race_result1->Ok()) + static_cast<int>(race_result2->Ok()) == 1);
    const auto raced_record = host.AdapterTrustStore()->Resolve("host-platform-c");
    REQUIRE(raced_record.has_value());
    REQUIRE(raced_record->generation == 2);
    REQUIRE(raced_record->descriptor_sha256 == sovereign::adapters::ComputeAdapterDescriptorSha256(replacement_c1) ||
        raced_record->descriptor_sha256 == sovereign::adapters::ComputeAdapterDescriptorSha256(replacement_c2));
    const auto raced_history = host.AdapterTrustStore()->History("host-platform-c");
    REQUIRE(raced_history.has_value());
    REQUIRE(raced_history->size() == 2);
    REQUIRE(raced_history->back().action == "replaced");


    host.Close();
    REQUIRE(host.Open());
    REQUIRE(host.AdapterTrustReady());

    const auto persisted = host.AdapterTrustStore()->Resolve("host-platform-a");
    REQUIRE(persisted.has_value());
    REQUIRE(persisted->descriptor_sha256 == replacement_digest);
    REQUIRE(persisted->revocation == sovereign::adapters::AdapterRevocationState::Revoked);
    REQUIRE(persisted->generation == 5);

    const auto persisted_history = host.AdapterTrustStore()->History("host-platform-a");
    REQUIRE(persisted_history.has_value());
    REQUIRE(persisted_history->size() == 5);
    REQUIRE(host.DiscoverAdapters(query, NowUnix()).empty());

    host.Close();
    const auto database_path = root / "data" / "adapters" / "trust.sqlite";
    sqlite3* raw_database = nullptr;
    REQUIRE(sqlite3_open(database_path.c_str(), &raw_database) == SQLITE_OK);
    REQUIRE(sqlite3_exec(raw_database,
        "UPDATE adapter_trust_events SET action='forged' "
        "WHERE adapter_id='host-platform-a' AND generation=2",
        nullptr, nullptr, nullptr) == SQLITE_OK);
    REQUIRE(sqlite3_close(raw_database) == SQLITE_OK);

    REQUIRE(host.Open());
    const auto corrupted = host.AdapterTrustStore()->Resolve("host-platform-a");
    REQUIRE(!corrupted.has_value());
    REQUIRE(corrupted.error().code == AdapterErrorCode::StorageFailure);
    host.Close();

    const auto symlink_path = root / "data" / "adapters" / "trust-link.sqlite";
    fs::create_symlink(database_path, symlink_path, ec);
    REQUIRE(!ec);
    sovereign::adapter_registry::SqliteAdapterTrustStore symlink_store(
        symlink_path.string());
    REQUIRE(!symlink_store.Ready());

    const auto insecure_directory = root / "insecure-parent";
    fs::create_directories(insecure_directory, ec);
    REQUIRE(!ec);
    fs::permissions(insecure_directory,
        fs::perms::owner_all | fs::perms::group_all | fs::perms::others_all,
        fs::perm_options::replace, ec);
    REQUIRE(!ec);
    sovereign::adapter_registry::SqliteAdapterTrustStore insecure_store(
        (insecure_directory / "trust.sqlite").string());
    REQUIRE(!insecure_store.Ready());
    fs::permissions(insecure_directory, fs::perms::owner_all,
        fs::perm_options::replace, ec);

    // A broken Core audit chain must block a new trust mutation before storage changes.
    sovereign::product::HostConfig audit_config;
    audit_config.data_root = root / "audit-failure-data";
    audit_config.source_root = fs::current_path();
    sovereign::product::SovereignHost audit_host(audit_config);
    REQUIRE(audit_host.Open());
    REQUIRE(audit_host.Capabilities().SetLockState(
        "infrastructure.adapter.trust",
        sovereign::capability::CapabilityLockState::Unlocked).Ok());
    REQUIRE(audit_host.Capabilities().SetEnabled("infrastructure.adapter.trust", true).Ok());
    const auto audit_requester = Principal(0x31);
    const auto audit_owner = Principal(0x32);
    auto descriptor_d = Descriptor("host-platform-d", audit_requester, "host-01");
    auto pin_d = Approve(audit_host, audit_requester, audit_owner,
        "sovereign.adapter.trust.pin", AdapterTrustPinEvidenceRef(descriptor_d));
    REQUIRE(pin_d.has_value());
    {
        std::ofstream tampered_audit(
            audit_config.data_root / "audit" / "audit.dat", std::ios::app);
        REQUIRE(tampered_audit.good());
        tampered_audit << "tampered\\n";
        tampered_audit.flush();
        REQUIRE(tampered_audit.good());
    }
    const auto audit_integrity = audit_host.Audit().VerifyChain();
    REQUIRE(audit_integrity.Ok());
    REQUIRE(!audit_integrity.value);
    const auto audit_denied = audit_host.AdapterTrust()->PinDescriptor(
        audit_requester, *pin_d, descriptor_d, NowUnix());
    REQUIRE(audit_denied.code == AdapterErrorCode::AuditUnavailable);
    const auto not_pinned = audit_host.AdapterTrustStore()->Resolve("host-platform-d");
    REQUIRE(!not_pinned.has_value());
    audit_host.Close();
    REQUIRE(audit_host.Metrics().Size() == 0);

    host.Close();
    REQUIRE(host.Metrics().Size() == 0);

    fs::remove_all(root, ec);
    return 0;
}
