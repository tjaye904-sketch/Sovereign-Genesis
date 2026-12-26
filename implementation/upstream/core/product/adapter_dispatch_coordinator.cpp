#include "adapter_dispatch_coordinator.hpp"

#include "../common/principal_id.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <limits>
#include <optional>
#include <set>
#include <string_view>
#include <type_traits>
#include <utility>

#include <openssl/evp.h>

namespace sovereign::product
{
namespace
{

using cognitive::CapabilityAvailability;
using cognitive::CapabilityAuthorizationStatus;
using cognitive::ExecutionDispatchIntent;
using cognitive::StepDispatchState;
using cognitive::StepExecutionReceipt;
using adapters::AdapterDispatchState;
using adapters::AdapterError;
using adapters::AdapterErrorCode;
using adapters::AdapterOperationRequest;
using adapters::AdapterOutcome;

void AppendField(std::string& output, std::string_view value)
{
    output += std::to_string(value.size());
    output.push_back(':');
    output.append(value);
}

void AppendScope(std::string& output, const adapters::AdapterScope& scope)
{
    AppendField(output, scope.principal_id);
    AppendField(output, scope.workspace_id);
    AppendField(output, scope.resource_type);
    AppendField(output, scope.resource_id);
    AppendField(output, scope.access_scope);
}

std::string HexDigest(const std::string& value)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &size,
            EVP_sha256(), nullptr) != 1 || size != 32)
        return {};

    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (unsigned int i = 0; i < size; ++i)
    {
        result.push_back(digits[digest[i] >> 4]);
        result.push_back(digits[digest[i] & 0x0fU]);
    }
    return result;
}

std::string DecisionHex(const governance::DecisionId& decision)
{
    return sovereign::ToHex(decision.bytes);
}

bool IsNilDecisionActor(const sovereign::PrincipalId& principal)
{
    return sovereign::IsNil(principal);
}

bool OwnerApproved(const governance::Decision& decision)
{
    return decision.status == governance::DecisionStatus::Approved &&
        decision.resolved_by_role == governance::GovernanceRole::Owner &&
        !decision.is_auto_approved &&
        !IsNilDecisionActor(decision.resolved_by) &&
        decision.revoked_unix_seconds == 0 &&
        IsNilDecisionActor(decision.revoked_by);
}

bool ValidPlanDigest(const std::string& value)
{
    if (value.size() != 71 || value.compare(0, 7, "sha256:") != 0)
        return false;
    return std::all_of(value.begin() + 7, value.end(),
        [](unsigned char ch) { return std::isxdigit(ch) != 0; });
}

std::optional<adapters::AdapterOperationPayload> MakePayload(
    adapters::AdapterKind kind,
    const adapters::AdapterScope& scope,
    const std::string& pinned_action)
{
    if (pinned_action.empty())
        return std::nullopt;
    switch (kind)
    {
    case adapters::AdapterKind::HostPlatform:
        if (scope.resource_type != "host")
            return std::nullopt;
        return adapters::HostPlatformOperation{scope.resource_id, pinned_action};
    case adapters::AdapterKind::Application:
        if (scope.resource_type != "application")
            return std::nullopt;
        return adapters::ApplicationOperation{scope.resource_id, pinned_action};
    case adapters::AdapterKind::WorkspaceRuntime:
        if (scope.resource_type != "workspace_runtime")
            return std::nullopt;
        return adapters::WorkspaceRuntimeOperation{
            scope.workspace_id, scope.resource_id, pinned_action};
    case adapters::AdapterKind::HardwareService:
        if (scope.resource_type != "hardware" && scope.resource_type != "service")
            return std::nullopt;
        return adapters::HardwareServiceOperation{scope.resource_id, pinned_action};
    }
    return std::nullopt;
}

std::string PayloadDigest(
    adapters::AdapterKind kind,
    const adapters::AdapterOperationPayload& payload)
{
    std::string canonical;
    AppendField(canonical, "sovereign.adapter-operation-payload.v1");
    AppendField(canonical, std::to_string(static_cast<unsigned>(kind)));
    std::visit([&](const auto& operation) {
        using T = std::decay_t<decltype(operation)>;
        if constexpr (std::is_same_v<T, adapters::HostPlatformOperation>)
        {
            AppendField(canonical, "host");
            AppendField(canonical, operation.host_resource_id);
            AppendField(canonical, operation.action);
        }
        else if constexpr (std::is_same_v<T, adapters::ApplicationOperation>)
        {
            AppendField(canonical, "application");
            AppendField(canonical, operation.application_id);
            AppendField(canonical, operation.action);
        }
        else if constexpr (std::is_same_v<T, adapters::WorkspaceRuntimeOperation>)
        {
            AppendField(canonical, "workspace-runtime");
            AppendField(canonical, operation.workspace_id);
            AppendField(canonical, operation.runtime_instance_id);
            AppendField(canonical, operation.action);
        }
        else
        {
            AppendField(canonical, "hardware-service");
            AppendField(canonical, operation.device_or_service_id);
            AppendField(canonical, operation.action);
        }
    }, payload);
    return HexDigest(canonical);
}

StepDispatchState DispatchState(AdapterDispatchState state)
{
    switch (state)
    {
    case AdapterDispatchState::NotDispatched: return StepDispatchState::NotDispatched;
    case AdapterDispatchState::Dispatched: return StepDispatchState::Dispatched;
    case AdapterDispatchState::Unknown: return StepDispatchState::Unknown;
    }
    return StepDispatchState::Unknown;
}

StepExecutionReceipt NotDispatched(const std::string& detail)
{
    return {false, detail, {}, StepDispatchState::NotDispatched};
}

StepExecutionReceipt Indeterminate(const std::string& detail, StepDispatchState state)
{
    return {false, detail, {}, state == StepDispatchState::NotDispatched
        ? StepDispatchState::Unknown : state};
}

const adapters::AdapterOperationContract* FindOperation(
    const adapters::AdapterDescriptor& descriptor,
    const std::string& operation_id)
{
    const auto found = std::find_if(
        descriptor.operations.begin(), descriptor.operations.end(),
        [&](const auto& operation) { return operation.operation_id == operation_id; });
    return found == descriptor.operations.end() ? nullptr : &*found;
}

bool SameRequirement(
    const cognitive::OperationRequirement& left,
    const cognitive::OperationRequirement& right)
{
    return left.requirement_id == right.requirement_id &&
        left.capability_id == right.capability_id &&
        left.operation_id == right.operation_id &&
        left.workspace_scope == right.workspace_scope &&
        left.resource_scopes == right.resource_scopes &&
        left.dependency_ids == right.dependency_ids &&
        left.risk == right.risk &&
        left.reversible == right.reversible &&
        left.uncertainty == right.uncertainty;
}

bool ValidSequenceDispatchStructure(const cognitive::ExecutionSequence& sequence)
{
    if (sequence.steps.empty() ||
        sequence.operation_requirements.size() != sequence.steps.size() ||
        sequence.capability_bindings.size() != sequence.operation_requirements.size())
        return false;

    std::set<std::string> requirement_ids;
    std::set<std::string> step_ids;
    std::set<std::string> binding_ids;
    for (const auto& requirement : sequence.operation_requirements)
    {
        if (requirement.requirement_id.empty() ||
            !requirement_ids.insert(requirement.requirement_id).second)
            return false;
    }
    for (const auto& step : sequence.steps)
    {
        if (!step.has_operation_requirement ||
            step.operation_requirement.requirement_id.empty() ||
            !step_ids.insert(step.operation_requirement.requirement_id).second)
            return false;
    }
    for (const auto& binding : sequence.capability_bindings)
    {
        if (binding.requirement_id.empty() ||
            !binding_ids.insert(binding.requirement_id).second)
            return false;
    }
    if (requirement_ids != step_ids || requirement_ids != binding_ids)
        return false;

    for (const auto& requirement : sequence.operation_requirements)
    {
        const auto step = std::find_if(
            sequence.steps.begin(), sequence.steps.end(),
            [&](const auto& value) {
                return value.operation_requirement.requirement_id == requirement.requirement_id;
            });
        const auto binding = std::find_if(
            sequence.capability_bindings.begin(), sequence.capability_bindings.end(),
            [&](const auto& value) { return value.requirement_id == requirement.requirement_id; });
        if (step == sequence.steps.end() || binding == sequence.capability_bindings.end() ||
            !SameRequirement(step->operation_requirement, requirement) ||
            binding->candidate_id.empty() || binding->provider_id.empty() ||
            binding->candidate_availability != CapabilityAvailability::Available ||
            binding->capability_id != requirement.capability_id ||
            binding->operation_id != requirement.operation_id ||
            binding->workspace_scope != requirement.workspace_scope ||
            binding->resource_scopes != requirement.resource_scopes ||
            binding->authorization_decision_ref.empty() ||
            binding->authorization_policy_version.empty() ||
            binding->provider_trust_ref.empty() ||
            binding->authorization_expires_unix_seconds == 0 ||
            step->candidate_id != binding->candidate_id ||
            step->provider_id != binding->provider_id ||
            step->authorization_decision_ref != binding->authorization_decision_ref)
            return false;
    }
    return true;
}

bool DecisionMatches(
    const governance::Decision& decision,
    const cognitive::ExecutionSequence& sequence,
    const governance::DecisionId& owner_decision)
{
    const auto expected_summary = sequence.intent_plan_sha256.empty()
        ? "Sequence execution for: " + sequence.goal
        : "Execute typed intent plan: " + sequence.plan_sha256;
    return OwnerApproved(decision) &&
        decision.id == owner_decision &&
        decision.requester == sequence.requester &&
        decision.action == "execute-plan" &&
        decision.summary == expected_summary &&
        decision.evidence_ref == "plan://" + sequence.plan_sha256 &&
        sequence.decision_id == owner_decision.bytes;
}

audit::AuditEntry MakeAuditEntry(
    const sovereign::PrincipalId& actor,
    const std::string& action,
    const std::string& adapter_id,
    const std::string& detail,
    std::uint64_t now)
{
    audit::AuditEntry entry;
    entry.unix_seconds = now;
    entry.category = "executor";
    entry.action = action;
    entry.actor = actor;
    entry.subject = adapter_id;
    entry.detail = detail;
    return entry;
}

} // namespace

AdapterDispatchCoordinator::AdapterDispatchCoordinator(
    const adapter_registry::AdapterProviderCatalog& catalog,
    const adapter_registry::AdapterDiscoveryService& discovery,
    const adapters::AdapterTrustRegistry& trust_registry,
    governance::GovernanceService& governance,
    audit::AuditLog& audit,
    Clock clock)
    : catalog_(catalog),
      discovery_(discovery),
      trust_registry_(trust_registry),
      governance_(governance),
      audit_(audit),
      clock_(std::move(clock))
{
}

std::uint64_t AdapterDispatchCoordinator::NowUnixSeconds() const
{
    if (clock_)
    {
        try
        {
            return clock_();
        }
        catch (...)
        {
            return 0;
        }
    }
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

StepExecutionReceipt AdapterDispatchCoordinator::Dispatch(
    const cognitive::ExecutionSequence& sequence,
    const governance::DecisionId& owner_decision,
    const cognitive::OrchestrationStep& step,
    const cognitive::CapabilityAuthorizationProvider& authorization,
    cognitive::ExecutionReplayLedger& replay_ledger) const
{
    if (!trust_registry_.Durable() || !ValidPlanDigest(sequence.plan_sha256) ||
        !ValidPlanDigest(sequence.intent_plan_sha256) ||
        sequence.plan_sha256 != cognitive::ComputeExecutionSequenceSha256(sequence) ||
        sovereign::IsNil(sequence.requester) || step.provider_id.empty() ||
        !step.has_operation_requirement ||
        sequence.decision_id != owner_decision.bytes ||
        !ValidSequenceDispatchStructure(sequence))
        return NotDispatched("adapter_dispatch_context_invalid");

    const auto& requirement = step.operation_requirement;
    if (requirement.requirement_id.empty() || requirement.operation_id.empty() ||
        requirement.workspace_scope.empty() || requirement.resource_scopes.size() != 1)
        return NotDispatched("adapter_dispatch_requires_one_exact_resource_scope");

    const auto requirement_it = std::find_if(
        sequence.operation_requirements.begin(), sequence.operation_requirements.end(),
        [&](const auto& candidate) { return candidate.requirement_id == requirement.requirement_id; });
    const auto requirement_count = std::count_if(
        sequence.operation_requirements.begin(), sequence.operation_requirements.end(),
        [&](const auto& candidate) { return candidate.requirement_id == requirement.requirement_id; });
    const auto step_it = std::find_if(
        sequence.steps.begin(), sequence.steps.end(),
        [&](const auto& candidate) {
            return candidate.has_operation_requirement &&
                candidate.operation_requirement.requirement_id == requirement.requirement_id;
        });
    const auto step_count = std::count_if(
        sequence.steps.begin(), sequence.steps.end(),
        [&](const auto& candidate) {
            return candidate.has_operation_requirement &&
                candidate.operation_requirement.requirement_id == requirement.requirement_id;
        });
    if (requirement_count != 1 || step_count != 1 ||
        requirement_it == sequence.operation_requirements.end() ||
        !SameRequirement(*requirement_it, requirement) ||
        step_it == sequence.steps.end() ||
        step_it->action != step.action || step_it->provider_id != step.provider_id ||
        step_it->candidate_id != step.candidate_id ||
        step_it->authorization_decision_ref != step.authorization_decision_ref)
        return NotDispatched("adapter_dispatch_step_not_bound_to_exact_sequence");
    const auto step_index = static_cast<std::size_t>(
        std::distance(sequence.steps.begin(), step_it));

    const auto binding_it = std::find_if(
        sequence.capability_bindings.begin(), sequence.capability_bindings.end(),
        [&](const auto& binding) { return binding.requirement_id == requirement.requirement_id; });
    const auto binding_count = std::count_if(
        sequence.capability_bindings.begin(), sequence.capability_bindings.end(),
        [&](const auto& binding) { return binding.requirement_id == requirement.requirement_id; });
    if (binding_it == sequence.capability_bindings.end() || binding_count != 1)
        return NotDispatched("adapter_dispatch_capability_binding_missing_or_ambiguous");
    const auto& binding = *binding_it;
    if (binding.candidate_id != step.candidate_id ||
        binding.provider_id != step.provider_id ||
        binding.authorization_decision_ref != step.authorization_decision_ref ||
        binding.capability_id != requirement.capability_id ||
        binding.operation_id != requirement.operation_id ||
        binding.workspace_scope != requirement.workspace_scope ||
        binding.resource_scopes != requirement.resource_scopes ||
        binding.candidate_availability != CapabilityAvailability::Available ||
        binding.authorization_decision_ref.empty() ||
        binding.authorization_policy_version.empty() ||
        binding.provider_trust_ref.empty() ||
        binding.authorization_expires_unix_seconds == 0)
        return NotDispatched("adapter_dispatch_capability_binding_mismatch");

    cognitive::CapabilityCandidate capability_candidate;
    capability_candidate.candidate_id = binding.candidate_id;
    capability_candidate.provider_id = binding.provider_id;
    capability_candidate.capability_id = binding.capability_id;
    capability_candidate.operation_id = binding.operation_id;
    capability_candidate.workspace_scope = binding.workspace_scope;
    capability_candidate.resource_scopes = binding.resource_scopes;
    capability_candidate.availability = binding.candidate_availability;
    capability_candidate.provenance = binding.provenance;
    capability_candidate.evidence_refs = binding.evidence_refs;
    capability_candidate.constraints = binding.constraints;

    const auto revalidate_capability = [&](std::uint64_t now) {
        cognitive::CapabilityAuthorizationResult result;
        try
        {
            result = authorization.Revalidate(
                sequence.requester, sequence.intent_plan_sha256, requirement,
                capability_candidate, binding.authorization_decision_ref,
                binding.authorization_policy_version, binding.provider_trust_ref,
                binding.authorization_expires_unix_seconds);
        }
        catch (...)
        {
            result.status = CapabilityAuthorizationStatus::Unavailable;
        }
        return result.status == CapabilityAuthorizationStatus::Permitted &&
            result.decision_ref == binding.authorization_decision_ref &&
            result.policy_version == binding.authorization_policy_version &&
            result.provider_trust_ref == binding.provider_trust_ref &&
            result.expires_unix_seconds == binding.authorization_expires_unix_seconds &&
            result.expires_unix_seconds > now;
    };

    const auto& resource = requirement.resource_scopes.front();
    adapters::AdapterScope scope{
        sovereign::ToHex(sequence.requester.bytes),
        requirement.workspace_scope,
        resource.resource_type,
        resource.resource_id,
        resource.access_scope};

    std::shared_ptr<adapters::AdapterProvider> provider;
    adapters::AdapterDescriptor discovered_descriptor;
    std::size_t provider_matches = 0;
    for (const auto& candidate : catalog_.Snapshot())
    {
        if (!candidate)
            continue;
        try
        {
            const auto descriptor = candidate->Describe();
            if (descriptor.adapter_id == binding.provider_id)
            {
                provider = candidate;
                discovered_descriptor = descriptor;
                ++provider_matches;
            }
        }
        catch (...)
        {
            // A provider that cannot describe itself cannot be selected.
        }
    }
    if (provider_matches != 1 || !provider)
        return NotDispatched("adapter_dispatch_provider_identity_missing_or_ambiguous");

    const auto now = NowUnixSeconds();
    if (now == 0)
        return NotDispatched("adapter_dispatch_clock_unavailable");
    const auto initial_decision = governance_.Get(owner_decision);
    if (!initial_decision.Ok() ||
        !DecisionMatches(initial_decision.value, sequence, owner_decision))
        return NotDispatched("adapter_dispatch_owner_decision_not_current");
    if (!revalidate_capability(now))
        return NotDispatched("adapter_dispatch_capability_authorization_not_current");
    const adapter_registry::AdapterDiscoveryQuery query{
        provider->Kind(), scope, requirement.operation_id};
    const auto candidates = discovery_.Discover(query, now, false);
    const adapter_registry::AdapterDiscoveryCandidate* selected = nullptr;
    for (const auto& candidate : candidates)
    {
        if (candidate.descriptor.adapter_id != binding.provider_id)
            continue;
        if (selected != nullptr)
            return NotDispatched("adapter_dispatch_provider_identity_ambiguous");
        selected = &candidate;
    }
    if (selected == nullptr || !selected->eligible ||
        selected->provider != provider)
        return NotDispatched("adapter_dispatch_provider_not_trusted_healthy_or_in_scope");

    const auto& descriptor = selected->descriptor;
    const auto& trust = selected->trust;
    const auto descriptor_digest = adapters::ComputeAdapterDescriptorSha256(descriptor);
    if (descriptor_digest.empty() || trust.trust_reference != binding.provider_trust_ref ||
        trust.revocation != adapters::AdapterRevocationState::Active ||
        trust.expires_at_unix_seconds <= now ||
        descriptor.expires_at_unix_seconds <= now)
        return NotDispatched("adapter_dispatch_trust_binding_invalid");

    const auto* operation = FindOperation(descriptor, requirement.operation_id);
    if (operation == nullptr)
        return NotDispatched("adapter_dispatch_operation_not_declared");

    // The caller cannot choose a provider action. Core constructs the typed
    // payload from the exact action pinned in the trusted descriptor.
    const auto payload_value = MakePayload(descriptor.kind, scope, operation->payload_action);
    if (!payload_value)
        return NotDispatched("adapter_dispatch_payload_not_supported_by_trusted_contract");
    const auto& payload = *payload_value;
    const auto payload_digest = PayloadDigest(descriptor.kind, payload);
    if (payload_digest.empty())
        return NotDispatched("adapter_dispatch_payload_digest_failed");

    const auto decision_ref = "decision://" + DecisionHex(owner_decision);
    const auto idempotency_canonical = [&] {
        std::string canonical;
        AppendField(canonical, "sovereign.adapter-dispatch-idempotency.v1");
        AppendField(canonical, sequence.plan_sha256);
        AppendField(canonical, decision_ref);
        AppendField(canonical, std::to_string(step_index));
        AppendField(canonical, descriptor.adapter_id);
        AppendField(canonical, descriptor_digest);
        AppendField(canonical, std::to_string(trust.generation));
        AppendField(canonical, requirement.operation_id);
        AppendScope(canonical, scope);
        AppendField(canonical, payload_digest);
        return canonical;
    }();
    const auto idempotency_digest = HexDigest(idempotency_canonical);
    if (idempotency_digest.empty())
        return NotDispatched("adapter_dispatch_idempotency_digest_failed");
    const auto idempotency_key = "sha256:" + idempotency_digest;
    const auto request_id = "adapter-request://" + idempotency_key;

    const auto ttl_deadline = now > std::numeric_limits<std::uint64_t>::max() - 30
        ? std::numeric_limits<std::uint64_t>::max() : now + 30;
    const auto expires_at = std::min({
        ttl_deadline,
        binding.authorization_expires_unix_seconds,
        trust.expires_at_unix_seconds,
        descriptor.expires_at_unix_seconds});
    if (expires_at <= now)
        return NotDispatched("adapter_dispatch_authorization_expired");

    std::string authorization_canonical;
    AppendField(authorization_canonical, "sovereign.adapter-authorization.v1");
    AppendField(authorization_canonical, sequence.plan_sha256);
    AppendField(authorization_canonical, sequence.intent_plan_sha256);
    AppendField(authorization_canonical, sovereign::ToHex(sequence.requester.bytes));
    AppendField(authorization_canonical, decision_ref);
    AppendField(authorization_canonical, binding.authorization_decision_ref);
    AppendField(authorization_canonical, binding.authorization_policy_version);
    AppendField(authorization_canonical, trust.trust_reference);
    AppendField(authorization_canonical, descriptor_digest);
    AppendField(authorization_canonical, std::to_string(trust.generation));
    AppendField(authorization_canonical, requirement.operation_id);
    AppendScope(authorization_canonical, scope);
    AppendField(authorization_canonical, payload_digest);
    AppendField(authorization_canonical, idempotency_key);
    const auto authorization_digest = HexDigest(authorization_canonical);
    if (authorization_digest.empty())
        return NotDispatched("adapter_dispatch_authorization_digest_failed");

    AdapterOperationRequest request;
    request.context.request_id = request_id;
    request.context.requester_id = sovereign::ToHex(sequence.requester.bytes);
    request.context.scope = scope;
    request.context.operation_id = requirement.operation_id;
    request.context.permissions = {operation->permission};
    request.context.capability_decision_ref = binding.authorization_decision_ref;
    request.context.governance_decision_ref = decision_ref;
    request.context.authorization_digest = authorization_digest;
    request.context.policy_version = binding.authorization_policy_version;
    request.context.provider_trust_ref = trust.trust_reference;
    request.context.idempotency_key = idempotency_key;
    request.context.payload_sha256 = payload_digest;
    request.context.issued_at_unix_seconds = now;
    request.context.expires_at_unix_seconds = expires_at;
    request.payload = payload;

    if (const auto validation = adapters::ValidateAdapterInvocation(
            descriptor, trust, request, now);
        !validation.Ok())
        return NotDispatched("adapter_dispatch_request_validation_failed");

    const auto chain = audit_.VerifyChain();
    if (!chain.Ok() || !chain.value)
        return NotDispatched("adapter_dispatch_audit_chain_unavailable");

    const auto audit_detail =
        "plan=" + sequence.plan_sha256 +
        ";decision=" + decision_ref +
        ";request=" + request_id +
        ";idempotency=" + idempotency_key +
        ";descriptor=" + descriptor_digest +
        ";trust_generation=" + std::to_string(trust.generation) +
        ";operation=" + requirement.operation_id +
        ";payload_sha256=" + payload_digest;
    const auto audit_now = NowUnixSeconds();
    if (!audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.intent", descriptor.adapter_id,
            audit_detail, audit_now)).Ok())
        return NotDispatched("adapter_dispatch_preflight_audit_failed");

    cognitive::ExecutionLedgerKey ledger_key;
    ledger_key.plan_sha256 = sequence.plan_sha256;
    ledger_key.decision_id = sequence.decision_id;
    ExecutionDispatchIntent intent;
    intent.request_id = request_id;
    intent.idempotency_key = idempotency_key;
    intent.adapter_id = descriptor.adapter_id;
    intent.descriptor_sha256 = descriptor_digest;
    intent.payload_sha256 = payload_digest;
    intent.trust_generation = trust.generation;
    if (replay_ledger.RecordDispatchIntent(ledger_key, step_index, intent) !=
        cognitive::ExecutionLedgerError::Ok)
    {
        static_cast<void>(audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.intent_persist_failed",
            descriptor.adapter_id, "step=" + std::to_string(step_index), NowUnixSeconds())));
        return NotDispatched("adapter_dispatch_intent_persistence_failed");
    }

    // Last-moment revalidation occurs after the durable intent and immediately
    // before provider invocation. Any failure remains pre-dispatch and is
    // closed by the caller's known-not-dispatched ledger transition.
    const auto final_now = NowUnixSeconds();
    adapters::AdapterDescriptor final_descriptor;
    adapters::AdapterHealthReport final_health;
    std::expected<adapters::AdapterTrustRecord, AdapterError> final_trust =
        std::unexpected(AdapterError{AdapterErrorCode::StorageFailure,
            AdapterDispatchState::NotDispatched, false, "trust_resolution_unavailable"});
    try
    {
        final_descriptor = provider->Describe();
        final_health = provider->Health();
        final_trust = trust_registry_.Resolve(descriptor.adapter_id);
    }
    catch (...)
    {
        static_cast<void>(audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.aborted_before_invoke",
            descriptor.adapter_id, "provider_revalidation_exception", final_now)));
        return NotDispatched("adapter_dispatch_provider_revalidation_failed");
    }

    if (final_now == 0 || final_now >= request.context.expires_at_unix_seconds ||
        !final_trust ||
        final_descriptor.adapter_id != descriptor.adapter_id ||
        adapters::ComputeAdapterDescriptorSha256(final_descriptor) != descriptor_digest ||
        final_trust->generation != trust.generation ||
        final_trust->trust_reference != trust.trust_reference ||
        final_trust->revocation != adapters::AdapterRevocationState::Active ||
        !adapters::ValidateAdapterConformance(
            final_descriptor, final_health, provider->Kind(), *final_trust,
            final_now, false).conformant ||
        !adapters::ValidateAdapterInvocation(
            final_descriptor, *final_trust, request, final_now).Ok())
    {
        static_cast<void>(audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.aborted_before_invoke",
            descriptor.adapter_id, "descriptor_health_trust_or_scope_changed", final_now)));
        return NotDispatched("adapter_dispatch_final_trust_revalidation_failed");
    }

    const auto current_decision = governance_.Get(owner_decision);
    if (!current_decision.Ok() ||
        !DecisionMatches(current_decision.value, sequence, owner_decision))
    {
        static_cast<void>(audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.aborted_before_invoke",
            descriptor.adapter_id, "owner_decision_changed", final_now)));
        return NotDispatched("adapter_dispatch_owner_decision_revalidation_failed");
    }

    if (!revalidate_capability(final_now))
    {
        static_cast<void>(audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.aborted_before_invoke",
            descriptor.adapter_id, "capability_authorization_changed", final_now)));
        return NotDispatched("adapter_dispatch_capability_revalidation_failed");
    }

    // Capability revalidation may cross a scheduling boundary. Re-read the
    // provider descriptor, health, and durable trust generation after it so a
    // concurrent replacement/suspension during authorization cannot slip
    // through using the earlier discovery snapshot.
    adapters::AdapterDescriptor dispatch_descriptor;
    adapters::AdapterHealthReport dispatch_health;
    std::expected<adapters::AdapterTrustRecord, AdapterError> dispatch_trust =
        std::unexpected(AdapterError{AdapterErrorCode::StorageFailure,
            AdapterDispatchState::NotDispatched, false, "dispatch_trust_resolution_unavailable"});
    try
    {
        dispatch_descriptor = provider->Describe();
        dispatch_health = provider->Health();
        dispatch_trust = trust_registry_.Resolve(descriptor.adapter_id);
    }
    catch (...)
    {
        static_cast<void>(audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.aborted_before_invoke",
            descriptor.adapter_id, "dispatch_boundary_revalidation_exception", NowUnixSeconds())));
        return NotDispatched("adapter_dispatch_boundary_revalidation_failed");
    }

    const auto dispatch_now = NowUnixSeconds();
    if (dispatch_now == 0 || dispatch_now >= request.context.expires_at_unix_seconds ||
        !dispatch_trust ||
        dispatch_descriptor.adapter_id != descriptor.adapter_id ||
        adapters::ComputeAdapterDescriptorSha256(dispatch_descriptor) != descriptor_digest ||
        dispatch_trust->generation != trust.generation ||
        dispatch_trust->trust_reference != trust.trust_reference ||
        dispatch_trust->revocation != adapters::AdapterRevocationState::Active ||
        dispatch_trust->expires_at_unix_seconds <= dispatch_now ||
        !adapters::ValidateAdapterConformance(
            dispatch_descriptor, dispatch_health, provider->Kind(), *dispatch_trust,
            dispatch_now, false).conformant ||
        !adapters::ValidateAdapterInvocation(
            dispatch_descriptor, *dispatch_trust, request, dispatch_now).Ok())
    {
        static_cast<void>(audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.aborted_before_invoke",
            descriptor.adapter_id, "trust_descriptor_health_or_scope_changed_at_dispatch_boundary",
            dispatch_now)));
        return NotDispatched("adapter_dispatch_boundary_trust_revalidation_failed");
    }

    adapters::AdapterResult provider_result;
    try
    {
        provider_result = provider->Invoke(request);
    }
    catch (...)
    {
        static_cast<void>(audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.indeterminate",
            descriptor.adapter_id, "provider_exception_after_invoke_started", NowUnixSeconds())));
        return Indeterminate("adapter_provider_exception_after_invoke", StepDispatchState::Unknown);
    }

    if (!provider_result)
    {
        const auto state = DispatchState(provider_result.error().dispatch_state);
        const auto action = state == StepDispatchState::NotDispatched
            ? "adapter.dispatch.rejected_before_invoke"
            : "adapter.dispatch.indeterminate";
        const auto detail = "adapter_error=" +
            std::string(adapters::ToString(provider_result.error().code)) +
            ";dispatch_state=" + std::to_string(static_cast<unsigned>(provider_result.error().dispatch_state));
        const bool audited = audit_.Append(MakeAuditEntry(
            sequence.requester, action, descriptor.adapter_id, detail, NowUnixSeconds())).Ok();
        if (!audited && state != StepDispatchState::NotDispatched)
            return Indeterminate("adapter_outcome_audit_failed_after_invoke", StepDispatchState::Unknown);
        return {false, detail, {}, state};
    }

    const auto& receipt = *provider_result;
    const auto receipt_now = NowUnixSeconds();
    if (!adapters::ValidateAdapterReceipt(
            final_descriptor, request, receipt, receipt_now).Ok())
    {
        static_cast<void>(audit_.Append(MakeAuditEntry(
            sequence.requester, "adapter.dispatch.indeterminate",
            descriptor.adapter_id, "provider_receipt_contract_validation_failed", receipt_now)));
        return Indeterminate("adapter_provider_receipt_invalid_after_invoke", StepDispatchState::Unknown);
    }

    const auto receipt_detail =
        "outcome=" + std::to_string(static_cast<unsigned>(receipt.outcome)) +
        ";dispatch_state=" + std::to_string(static_cast<unsigned>(receipt.dispatch_state)) +
        ";result_sha256=" + receipt.result_sha256 +
        ";evidence_count=" + std::to_string(receipt.evidence.size());
    const bool outcome_audited = audit_.Append(MakeAuditEntry(
        sequence.requester,
        receipt.outcome == AdapterOutcome::Succeeded
            ? "adapter.dispatch.provider_succeeded"
            : "adapter.dispatch.provider_incomplete",
        descriptor.adapter_id, receipt_detail, receipt_now)).Ok();

    const auto receipt_state = DispatchState(receipt.dispatch_state);
    if (!outcome_audited && receipt_state != StepDispatchState::NotDispatched)
        return Indeterminate("adapter_outcome_audit_failed_after_invoke", StepDispatchState::Unknown);

    switch (receipt.outcome)
    {
    case AdapterOutcome::Rejected:
        return {false, "adapter_rejected_before_dispatch", {}, StepDispatchState::NotDispatched};
    case AdapterOutcome::Accepted:
        return {false, "adapter_accepted_but_operation_not_yet_verified", {},
            StepDispatchState::Dispatched};
    case AdapterOutcome::Failed:
        return {false, "adapter_reported_failure", {}, receipt_state};
    case AdapterOutcome::Indeterminate:
        return Indeterminate("adapter_reported_indeterminate_outcome", StepDispatchState::Unknown);
    case AdapterOutcome::Succeeded:
        if (receipt.evidence.empty())
            return Indeterminate("adapter_success_missing_evidence", StepDispatchState::Unknown);
        return {true, "adapter_receipt_contract_validated;result_sha256=" + receipt.result_sha256,
            receipt.evidence.front().reference, StepDispatchState::Dispatched};
    }
    return Indeterminate("adapter_receipt_outcome_out_of_range", StepDispatchState::Unknown);
}

} // namespace sovereign::product
