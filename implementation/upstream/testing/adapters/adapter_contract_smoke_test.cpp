#include "adapter_contract.hpp"

#include <algorithm>
#include <cassert>
#include <string>
#include <utility>

using namespace sovereign::adapters;

namespace
{

constexpr std::uint64_t kNow = 200;
const std::string kDigest(64, 'a');

AdapterEvidence Evidence(
    const std::string& reference,
    const std::string& digest,
    std::uint64_t observed_at = 100)
{
    return {reference, digest, "fixture://adapter-contract-test", observed_at};
}

AdapterDescriptor Descriptor(
    AdapterKind kind,
    const std::string& resource_type,
    const std::string& resource_id,
    const std::string& workspace_id = {})
{
    AdapterDescriptor descriptor;
    descriptor.adapter_id = std::string(ToString(kind)) + "-fixture";
    descriptor.kind = kind;
    descriptor.version = {1, 2, 1, "fixture/1.0.0"};
    descriptor.operations = {
        {"resource.read", AdapterPermission::Read, false, true, "inspect"},
        {"resource.execute", AdapterPermission::Execute, true, false, "execute"}
    };
    descriptor.scopes = {
        {"owner-1", workspace_id, resource_type, resource_id, "exact"}
    };
    descriptor.evidence = {Evidence("fixture:descriptor", kDigest)};
    descriptor.expires_at_unix_seconds = 1000;
    descriptor.test_only = true;
    return descriptor;
}

AdapterTrustRecord Trust(const AdapterDescriptor& descriptor)
{
    const auto digest = ComputeAdapterDescriptorSha256(descriptor);
    constexpr std::uint64_t generation = 1;
    return {
        descriptor.adapter_id,
        digest,
        ComputeAdapterTrustReference(
            descriptor.adapter_id, generation, digest),
        1,
        0,
        AdapterRevocationState::Active,
        900,
        generation,
        "owner-enrollment-001",
        100,
        150
    };
}

AdapterHealthReport Health()
{
    return {
        AdapterHealthState::Healthy,
        150,
        {Evidence("fixture:health", std::string(64, 'b'))},
        "fixture provider healthy"
    };
}

AdapterOperationPayload Payload(
    AdapterKind kind,
    const AdapterScope& scope,
    const std::string& action)
{
    switch (kind)
    {
    case AdapterKind::HostPlatform:
        return HostPlatformOperation{scope.resource_id, action};
    case AdapterKind::Application:
        return ApplicationOperation{scope.resource_id, action};
    case AdapterKind::WorkspaceRuntime:
        return WorkspaceRuntimeOperation{
            scope.workspace_id, scope.resource_id, action};
    case AdapterKind::HardwareService:
        return HardwareServiceOperation{scope.resource_id, action};
    }
    return HostPlatformOperation{};
}

AdapterOperationRequest Request(
    const AdapterDescriptor& descriptor,
    const AdapterTrustRecord& trust,
    const std::string& operation_id = "resource.read",
    AdapterPermission permission = AdapterPermission::Read,
    const std::string& action = {})
{
    AdapterOperationRequest request;
    request.context.request_id = "request-001";
    request.context.requester_id = "owner-1";
    request.context.scope = descriptor.scopes.front();
    request.context.operation_id = operation_id;
    request.context.permissions = {permission};
    request.context.capability_decision_ref = "capability-decision-001";
    request.context.governance_decision_ref =
        operation_id == "resource.execute" ? "owner-decision-001" : "";
    request.context.authorization_digest = std::string(64, 'c');
    request.context.policy_version = "policy-v1";
    request.context.provider_trust_ref = trust.trust_reference;
    request.context.idempotency_key = "idempotency-001";
    request.context.payload_sha256 = std::string(64, 'd');
    request.context.issued_at_unix_seconds = 190;
    request.context.expires_at_unix_seconds = 300;
    const auto payload_action = action.empty()
        ? (operation_id == "resource.execute" ? "execute" : "inspect")
        : action;
    request.payload = Payload(descriptor.kind, descriptor.scopes.front(), payload_action);
    return request;
}

template <typename Interface>
class FixtureAdapter final : public Interface
{
public:
    FixtureAdapter(
        AdapterDescriptor descriptor,
        AdapterTrustRecord trust,
        AdapterHealthReport health)
        : descriptor_(std::move(descriptor)),
          trust_(std::move(trust)),
          health_(std::move(health))
    {
    }

    AdapterDescriptor Describe() const override { return descriptor_; }
    AdapterHealthReport Health() const override { return health_; }

    AdapterResult Invoke(const AdapterOperationRequest& request) override
    {
        const auto error = ValidateAdapterProviderRequest(
            *this, trust_, request, kNow, true);
        if (!error.Ok())
            return std::unexpected(error);

        AdapterReceipt receipt;
        receipt.adapter_id = descriptor_.adapter_id;
        receipt.adapter_version = descriptor_.version;
        receipt.request_id = request.context.request_id;
        receipt.operation_id = request.context.operation_id;
        receipt.scope = request.context.scope;
        receipt.outcome = AdapterOutcome::Succeeded;
        receipt.dispatch_state = AdapterDispatchState::Dispatched;
        receipt.result_sha256 = std::string(64, 'e');
        receipt.evidence = {Evidence("fixture:receipt", std::string(64, 'f'), kNow)};
        receipt.observed_at_unix_seconds = kNow;
        return receipt;
    }

private:
    AdapterDescriptor descriptor_;
    AdapterTrustRecord trust_;
    AdapterHealthReport health_;
};

template <typename Interface>
void CheckCategory(
    AdapterKind kind,
    const std::string& resource_type,
    const std::string& resource_id,
    const std::string& workspace_id = {})
{
    auto descriptor = Descriptor(kind, resource_type, resource_id, workspace_id);
    auto trust = Trust(descriptor);
    FixtureAdapter<Interface> adapter(descriptor, trust, Health());

    const auto conformance =
        ValidateAdapterConformance(adapter, trust, kNow, true);
    assert(conformance.conformant);
    assert(conformance.errors.empty());
    assert(adapter.Kind() == kind);

    const auto request = Request(descriptor, trust);
    const auto validation =
        ValidateAdapterProviderRequest(adapter, trust, request, kNow, true);
    assert(validation.Ok());

    const auto receipt = adapter.Invoke(request);
    assert(receipt.has_value());
    assert(receipt->adapter_id == descriptor.adapter_id);
    assert(receipt->dispatch_state == AdapterDispatchState::Dispatched);
    assert(receipt->outcome == AdapterOutcome::Succeeded);
    assert(ValidateAdapterReceipt(descriptor, request, *receipt, kNow).Ok());

    auto malformed_receipt = *receipt;
    malformed_receipt.dispatch_state = AdapterDispatchState::Unknown;
    assert(ValidateAdapterReceipt(descriptor, request, malformed_receipt, kNow).code ==
        AdapterErrorCode::InvalidRequest);
}

} // namespace

int main()
{
    CheckCategory<HostPlatformAdapter>(
        AdapterKind::HostPlatform, "host", "host-01");
    CheckCategory<ApplicationAdapter>(
        AdapterKind::Application, "application", "app-01", "workspace-01");
    CheckCategory<WorkspaceRuntimeAdapter>(
        AdapterKind::WorkspaceRuntime, "workspace_runtime",
        "runtime-01", "workspace-01");
    CheckCategory<HardwareServiceAdapter>(
        AdapterKind::HardwareService, "hardware", "gpu-01", "workspace-01");

    auto descriptor = Descriptor(
        AdapterKind::HostPlatform, "host", "host-01");
    auto trust = Trust(descriptor);

    // Canonical digest is independent of collection insertion order.
    auto reordered = descriptor;
    std::reverse(reordered.operations.begin(), reordered.operations.end());
    std::reverse(reordered.evidence.begin(), reordered.evidence.end());
    assert(ComputeAdapterDescriptorSha256(descriptor) ==
        ComputeAdapterDescriptorSha256(reordered));

    auto action_changed = descriptor;
    action_changed.operations.front().payload_action = "erase";
    assert(ComputeAdapterDescriptorSha256(descriptor) !=
        ComputeAdapterDescriptorSha256(action_changed));
    auto legacy_actionless = descriptor;
    legacy_actionless.operations.front().payload_action.clear();
    assert(ValidateAdapterDescriptor(legacy_actionless, kNow).code ==
        AdapterErrorCode::InvalidDescriptor);

    auto request = Request(descriptor, trust, "resource.execute",
        AdapterPermission::Execute);
    request.context.governance_decision_ref.clear();
    assert(ValidateAdapterInvocation(descriptor, trust, request, kNow).code ==
        AdapterErrorCode::MissingAuthorization);

    request = Request(descriptor, trust);
    request.context.permissions = {AdapterPermission::Read, AdapterPermission::Execute};
    assert(ValidateAdapterInvocation(descriptor, trust, request, kNow).code ==
        AdapterErrorCode::PermissionDenied);

    request = Request(descriptor, trust, "resource.read",
        AdapterPermission::Read, "destroy");
    assert(ValidateAdapterInvocation(descriptor, trust, request, kNow).code ==
        AdapterErrorCode::UnsupportedOperation);

    request = Request(descriptor, trust);
    request.context.scope.resource_id = "host-02";
    assert(ValidateAdapterInvocation(descriptor, trust, request, kNow).code ==
        AdapterErrorCode::ScopeMismatch);

    request = Request(descriptor, trust);
    request.context.requester_id = "intruder";
    assert(ValidateAdapterInvocation(descriptor, trust, request, kNow).code ==
        AdapterErrorCode::ScopeMismatch);

    request = Request(descriptor, trust);
    request.context.capability_decision_ref.clear();
    assert(ValidateAdapterInvocation(descriptor, trust, request, kNow).code ==
        AdapterErrorCode::MissingAuthorization);

    request = Request(descriptor, trust);
    request.context.expires_at_unix_seconds = kNow;
    assert(ValidateAdapterInvocation(descriptor, trust, request, kNow).code ==
        AdapterErrorCode::InvalidRequest);

    request = Request(descriptor, trust);
    request.payload = ApplicationOperation{"app-01", "inspect"};
    assert(ValidateAdapterInvocation(descriptor, trust, request, kNow).code ==
        AdapterErrorCode::ScopeMismatch);

    auto revoked = trust;
    revoked.revocation = AdapterRevocationState::Revoked;
    request = Request(descriptor, trust);
    assert(ValidateAdapterInvocation(descriptor, revoked, request, kNow).code ==
        AdapterErrorCode::Revoked);

    auto expired_trust = trust;
    expired_trust.expires_at_unix_seconds = kNow;
    assert(ValidateAdapterInvocation(descriptor, expired_trust, request, kNow).code ==
        AdapterErrorCode::Expired);

    auto mismatched_trust = trust;
    mismatched_trust.descriptor_sha256 = std::string(64, '0');
    assert(ValidateAdapterInvocation(descriptor, mismatched_trust, request, kNow).code ==
        AdapterErrorCode::Untrusted);

    auto incompatible_version = trust;
    incompatible_version.minimum_contract_major = 2;
    assert(ValidateAdapterInvocation(descriptor, incompatible_version, request, kNow).code ==
        AdapterErrorCode::VersionMismatch);

    AdapterError default_error;
    assert(!default_error.Ok());

    auto invalid_kind = descriptor;
    invalid_kind.kind = static_cast<AdapterKind>(255);
    assert(ValidateAdapterDescriptor(invalid_kind, kNow).code ==
        AdapterErrorCode::InvalidDescriptor);

    auto invalid_permission = descriptor;
    invalid_permission.operations.front().permission =
        static_cast<AdapterPermission>(255);
    assert(ValidateAdapterDescriptor(invalid_permission, kNow).code ==
        AdapterErrorCode::InvalidDescriptor);

    auto invalid_descriptor = descriptor;
    invalid_descriptor.operations.push_back(invalid_descriptor.operations.front());
    assert(ValidateAdapterDescriptor(invalid_descriptor, kNow).code ==
        AdapterErrorCode::InvalidDescriptor);

    auto invalid_evidence = descriptor;
    invalid_evidence.evidence.front().sha256 = "not-a-digest";
    assert(ValidateAdapterDescriptor(invalid_evidence, kNow).code ==
        AdapterErrorCode::EvidenceInvalid);

    auto expired_descriptor = descriptor;
    expired_descriptor.expires_at_unix_seconds = kNow;
    assert(ValidateAdapterDescriptor(expired_descriptor, kNow).code ==
        AdapterErrorCode::InvalidDescriptor);

    FixtureAdapter<HostPlatformAdapter> untrusted_test_adapter(
        descriptor, trust, Health());
    const auto test_only_rejected =
        ValidateAdapterConformance(untrusted_test_adapter, trust, kNow, false);
    assert(!test_only_rejected.conformant);
    assert(std::any_of(test_only_rejected.errors.begin(),
        test_only_rejected.errors.end(), [](const AdapterError& error) {
            return error.code == AdapterErrorCode::Untrusted;
        }));

    auto degraded = Health();
    degraded.state = AdapterHealthState::Degraded;
    FixtureAdapter<HostPlatformAdapter> degraded_adapter(
        descriptor, trust, degraded);
    const auto degraded_report =
        ValidateAdapterConformance(degraded_adapter, trust, kNow, true);
    assert(!degraded_report.conformant);
    const auto degraded_request = Request(descriptor, trust);
    assert(ValidateAdapterProviderRequest(
        degraded_adapter, trust, degraded_request, kNow, true).code ==
        AdapterErrorCode::Unavailable);

    return 0;
}
