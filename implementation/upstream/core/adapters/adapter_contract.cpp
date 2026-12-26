#include "adapter_contract.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <tuple>
#include <type_traits>
#include <utility>
#include <openssl/evp.h>

namespace sovereign::adapters
{
namespace
{

AdapterError MakeError(
    AdapterErrorCode code,
    const char* detail,
    AdapterDispatchState dispatch = AdapterDispatchState::NotDispatched,
    bool retryable = false)
{
    return AdapterError{code, dispatch, retryable, detail};
}

void AppendField(std::string& output, const std::string& value)
{
    output += std::to_string(value.size());
    output.push_back(':');
    output += value;
}

template <typename T>
void AppendNumber(std::string& output, T value)
{
    AppendField(output, std::to_string(static_cast<std::uint64_t>(value)));
}

void AppendBool(std::string& output, bool value)
{
    AppendField(output, value ? "1" : "0");
}

bool IsSha256(const std::string& value)
{
    if (value.size() != 64)
        return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return std::isxdigit(ch) != 0;
    });
}

std::string Hex(const unsigned char* bytes, unsigned int size)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(static_cast<std::size_t>(size) * 2);
    for (unsigned int i = 0; i < size; ++i)
    {
        result.push_back(digits[(bytes[i] >> 4) & 0x0f]);
        result.push_back(digits[bytes[i] & 0x0f]);
    }
    return result;
}

bool ValidEvidence(const AdapterEvidence& evidence)
{
    return !evidence.reference.empty() &&
        IsSha256(evidence.sha256) &&
        !evidence.provenance.empty() &&
        evidence.observed_at_unix_seconds != 0;
}

bool ContainsScope(
    const std::vector<AdapterScope>& scopes,
    const AdapterScope& requested)
{
    return std::find(scopes.begin(), scopes.end(), requested) != scopes.end();
}

const AdapterOperationContract* FindOperation(
    const AdapterDescriptor& descriptor,
    const std::string& operation_id)
{
    const auto it = std::find_if(
        descriptor.operations.begin(),
        descriptor.operations.end(),
        [&](const AdapterOperationContract& operation) {
            return operation.operation_id == operation_id;
        });
    return it == descriptor.operations.end() ? nullptr : &*it;
}

std::string_view PayloadAction(const AdapterOperationPayload& payload)
{
    return std::visit([](const auto& operation) -> std::string_view {
        return operation.action;
    }, payload);
}

bool PayloadMatchesScope(
    AdapterKind kind,
    const AdapterOperationPayload& payload,
    const AdapterScope& scope)
{
    switch (kind)
    {
    case AdapterKind::HostPlatform:
    {
        const auto* value = std::get_if<HostPlatformOperation>(&payload);
        return value != nullptr &&
            scope.resource_type == "host" &&
            value->host_resource_id == scope.resource_id &&
            !value->action.empty();
    }
    case AdapterKind::Application:
    {
        const auto* value = std::get_if<ApplicationOperation>(&payload);
        return value != nullptr &&
            scope.resource_type == "application" &&
            value->application_id == scope.resource_id &&
            !value->action.empty();
    }
    case AdapterKind::WorkspaceRuntime:
    {
        const auto* value = std::get_if<WorkspaceRuntimeOperation>(&payload);
        return value != nullptr &&
            scope.resource_type == "workspace_runtime" &&
            value->workspace_id == scope.workspace_id &&
            value->runtime_instance_id == scope.resource_id &&
            !value->action.empty();
    }
    case AdapterKind::HardwareService:
    {
        const auto* value = std::get_if<HardwareServiceOperation>(&payload);
        return value != nullptr &&
            (scope.resource_type == "hardware" || scope.resource_type == "service") &&
            value->device_or_service_id == scope.resource_id &&
            !value->action.empty();
    }
    }
    return false;
}

bool RequiresOwnerApproval(const AdapterOperationContract& operation)
{
    if (operation.owner_approval_required)
        return true;

    switch (operation.permission)
    {
    case AdapterPermission::Observe:
    case AdapterPermission::Read:
        return false;
    case AdapterPermission::Mutate:
    case AdapterPermission::Execute:
    case AdapterPermission::Administer:
    case AdapterPermission::Destroy:
        return true;
    }
    return true;
}

void AppendScope(std::string& output, const AdapterScope& scope)
{
    AppendField(output, scope.principal_id);
    AppendField(output, scope.workspace_id);
    AppendField(output, scope.resource_type);
    AppendField(output, scope.resource_id);
    AppendField(output, scope.access_scope);
}

void AppendEvidence(std::string& output, const AdapterEvidence& evidence)
{
    AppendField(output, evidence.reference);
    AppendField(output, evidence.sha256);
    AppendField(output, evidence.provenance);
    AppendNumber(output, evidence.observed_at_unix_seconds);
}

} // namespace

std::string ComputeAdapterDescriptorSha256(const AdapterDescriptor& descriptor)
{
    std::string canonical;
    AppendField(canonical, "sovereign.adapter-descriptor.v2");
    AppendField(canonical, descriptor.adapter_id);
    AppendNumber(canonical, descriptor.kind);
    AppendNumber(canonical, descriptor.version.contract_major);
    AppendNumber(canonical, descriptor.version.contract_minor);
    AppendNumber(canonical, descriptor.version.protocol_version);
    AppendField(canonical, descriptor.version.implementation_version);
    AppendNumber(canonical, descriptor.expires_at_unix_seconds);
    AppendBool(canonical, descriptor.test_only);

    auto operations = descriptor.operations;
    std::sort(operations.begin(), operations.end(),
        [](const auto& left, const auto& right) {
            return std::tie(left.operation_id, left.permission,
                            left.owner_approval_required, left.idempotent,
                            left.payload_action) <
                std::tie(right.operation_id, right.permission,
                         right.owner_approval_required, right.idempotent,
                         right.payload_action);
        });
    AppendNumber(canonical, operations.size());
    for (const auto& operation : operations)
    {
        AppendField(canonical, operation.operation_id);
        AppendNumber(canonical, operation.permission);
        AppendBool(canonical, operation.owner_approval_required);
        AppendBool(canonical, operation.idempotent);
        AppendField(canonical, operation.payload_action);
    }

    auto scopes = descriptor.scopes;
    std::sort(scopes.begin(), scopes.end(),
        [](const auto& left, const auto& right) {
            return std::tie(left.principal_id, left.workspace_id,
                            left.resource_type, left.resource_id, left.access_scope) <
                std::tie(right.principal_id, right.workspace_id,
                         right.resource_type, right.resource_id, right.access_scope);
        });
    AppendNumber(canonical, scopes.size());
    for (const auto& scope : scopes)
        AppendScope(canonical, scope);

    auto evidence = descriptor.evidence;
    std::sort(evidence.begin(), evidence.end(),
        [](const auto& left, const auto& right) {
            return std::tie(left.reference, left.sha256, left.provenance,
                            left.observed_at_unix_seconds) <
                std::tie(right.reference, right.sha256, right.provenance,
                         right.observed_at_unix_seconds);
        });
    AppendNumber(canonical, evidence.size());
    for (const auto& item : evidence)
        AppendEvidence(canonical, item);

    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(
            canonical.data(), canonical.size(), digest.data(), &digest_size,
            EVP_sha256(), nullptr) != 1)
        return {};
    return Hex(digest.data(), digest_size);
}

std::string ComputeAdapterTrustReference(
    const std::string& adapter_id,
    std::uint64_t generation,
    const std::string& descriptor_sha256)
{
    if (adapter_id.empty() || adapter_id.size() > 128 || generation == 0 ||
        !IsSha256(descriptor_sha256))
        return {};

    return "adapter-trust:" + adapter_id + ":" +
        std::to_string(generation) + ":" + descriptor_sha256;
}

AdapterError ValidateAdapterDescriptor(
    const AdapterDescriptor& descriptor,
    std::uint64_t now_unix_seconds)
{
    if (descriptor.adapter_id.empty() ||
        descriptor.version.contract_major == 0 ||
        descriptor.version.protocol_version == 0 ||
        descriptor.version.implementation_version.empty() ||
        descriptor.expires_at_unix_seconds <= now_unix_seconds)
        return MakeError(AdapterErrorCode::InvalidDescriptor,
            "adapter identity, version, implementation, and future expiry are required");

    if (static_cast<std::uint8_t>(descriptor.kind) > static_cast<std::uint8_t>(AdapterKind::HardwareService))
        return MakeError(AdapterErrorCode::InvalidDescriptor, "unknown adapter kind");

    if (descriptor.operations.empty() || descriptor.scopes.empty() ||
        descriptor.evidence.empty())
        return MakeError(AdapterErrorCode::InvalidDescriptor,
            "operations, explicit scopes, and provenance evidence are required");

    for (std::size_t i = 0; i < descriptor.operations.size(); ++i)
    {
        const auto& operation = descriptor.operations[i];
        if (operation.operation_id.empty() || operation.payload_action.empty() ||
            operation.payload_action.size() > 128 ||
            operation.payload_action.find('\0') != std::string::npos ||
            static_cast<std::uint8_t>(operation.permission) > static_cast<std::uint8_t>(AdapterPermission::Destroy))
            return MakeError(AdapterErrorCode::InvalidDescriptor,
                "operation identifiers and permission classes must be valid");
        for (std::size_t j = i + 1; j < descriptor.operations.size(); ++j)
        {
            if (operation.operation_id == descriptor.operations[j].operation_id)
                return MakeError(AdapterErrorCode::InvalidDescriptor,
                    "duplicate operation identifier");
        }
    }

    for (std::size_t i = 0; i < descriptor.scopes.size(); ++i)
    {
        const auto& scope = descriptor.scopes[i];
        if (scope.principal_id.empty() || scope.resource_type.empty() ||
            scope.resource_id.empty() || scope.access_scope.empty())
            return MakeError(AdapterErrorCode::InvalidDescriptor,
                "adapter scopes must identify a concrete resource and access scope");
        for (std::size_t j = i + 1; j < descriptor.scopes.size(); ++j)
        {
            if (scope == descriptor.scopes[j])
                return MakeError(AdapterErrorCode::InvalidDescriptor,
                    "duplicate adapter scope");
        }
    }

    for (const auto& evidence : descriptor.evidence)
    {
        if (!ValidEvidence(evidence) || evidence.observed_at_unix_seconds > now_unix_seconds)
            return MakeError(AdapterErrorCode::EvidenceInvalid,
                "descriptor evidence must contain a valid digest, provenance, and non-future observation time");
    }

    if (ComputeAdapterDescriptorSha256(descriptor).empty())
        return MakeError(AdapterErrorCode::DigestFailure,
            "adapter descriptor SHA-256 could not be computed");

    return MakeError(AdapterErrorCode::Ok, "");
}

AdapterError ValidateAdapterInvocation(
    const AdapterDescriptor& descriptor,
    const AdapterTrustRecord& trust,
    const AdapterOperationRequest& request,
    std::uint64_t now_unix_seconds)
{
    if (const auto error = ValidateAdapterDescriptor(descriptor, now_unix_seconds);
        !error.Ok())
        return error;

    if (trust.adapter_id != descriptor.adapter_id ||
        trust.descriptor_sha256 != ComputeAdapterDescriptorSha256(descriptor) ||
        trust.generation == 0 || trust.owner_decision_ref.empty() ||
        trust.enrolled_at_unix_seconds == 0 ||
        trust.updated_at_unix_seconds < trust.enrolled_at_unix_seconds ||
        trust.updated_at_unix_seconds > now_unix_seconds ||
        trust.trust_reference != ComputeAdapterTrustReference(
            trust.adapter_id, trust.generation, trust.descriptor_sha256))
        return MakeError(AdapterErrorCode::Untrusted,
            "adapter identity or descriptor does not match the Core-owned trust pin");

    if (trust.revocation != AdapterRevocationState::Active)
    {
        const auto code = trust.revocation == AdapterRevocationState::Expired
            ? AdapterErrorCode::Expired : AdapterErrorCode::Revoked;
        return MakeError(code, "adapter trust is not active");
    }

    if (trust.expires_at_unix_seconds <= now_unix_seconds)
        return MakeError(AdapterErrorCode::Expired, "adapter trust pin has expired");

    if (descriptor.version.contract_major != trust.minimum_contract_major ||
        descriptor.version.contract_minor < trust.minimum_contract_minor)
        return MakeError(AdapterErrorCode::VersionMismatch,
            "adapter contract version is below the Core-pinned minimum");

    const auto& context = request.context;
    if (context.request_id.empty() || context.requester_id.empty() ||
        context.operation_id.empty() || context.idempotency_key.empty() ||
        !IsSha256(context.payload_sha256) ||
        context.issued_at_unix_seconds == 0 ||
        context.expires_at_unix_seconds <= context.issued_at_unix_seconds ||
        context.issued_at_unix_seconds > now_unix_seconds ||
        context.expires_at_unix_seconds <= now_unix_seconds)
        return MakeError(AdapterErrorCode::InvalidRequest,
            "request identity, payload digest, idempotency key, and live time bounds are required");

    if (context.scope.principal_id != context.requester_id)
        return MakeError(AdapterErrorCode::ScopeMismatch,
            "requester identity does not match the principal pinned in the resource scope");

    if (context.capability_decision_ref.empty() ||
        context.authorization_digest.empty() ||
        !IsSha256(context.authorization_digest) ||
        context.policy_version.empty() ||
        context.provider_trust_ref != trust.trust_reference)
        return MakeError(AdapterErrorCode::MissingAuthorization,
            "Core capability decision, authorization digest, policy version, and trust reference are required");

    const auto* operation = FindOperation(descriptor, context.operation_id);
    if (operation == nullptr)
        return MakeError(AdapterErrorCode::UnsupportedOperation,
            "operation is not declared by the trusted adapter descriptor");

    if (PayloadAction(request.payload) != operation->payload_action)
        return MakeError(AdapterErrorCode::UnsupportedOperation,
            "typed payload action does not match the action pinned to this operation");

    if (!ContainsScope(descriptor.scopes, context.scope))
        return MakeError(AdapterErrorCode::ScopeMismatch,
            "request scope is not contained in the adapter's exact pinned scope");

    if (context.permissions.size() != 1 ||
        context.permissions.front() != operation->permission)
        return MakeError(AdapterErrorCode::PermissionDenied,
            "request must carry exactly the permission declared for this operation");

    if (RequiresOwnerApproval(*operation) && context.governance_decision_ref.empty())
        return MakeError(AdapterErrorCode::MissingAuthorization,
            "mutating, executing, administrative, and destructive operations require an Owner governance decision");

    if (!PayloadMatchesScope(descriptor.kind, request.payload, context.scope))
        return MakeError(AdapterErrorCode::ScopeMismatch,
            "typed operation payload does not match the adapter kind and requested resource scope");

    return MakeError(AdapterErrorCode::Ok, "");
}

AdapterError ValidateAdapterReceipt(
    const AdapterDescriptor& descriptor,
    const AdapterOperationRequest& request,
    const AdapterReceipt& receipt,
    std::uint64_t now_unix_seconds)
{
    if (const auto error = ValidateAdapterDescriptor(descriptor, now_unix_seconds);
        !error.Ok())
        return error;

    const auto& version = descriptor.version;
    if (receipt.adapter_id != descriptor.adapter_id ||
        receipt.adapter_version.contract_major != version.contract_major ||
        receipt.adapter_version.contract_minor != version.contract_minor ||
        receipt.adapter_version.protocol_version != version.protocol_version ||
        receipt.adapter_version.implementation_version != version.implementation_version ||
        receipt.request_id != request.context.request_id ||
        receipt.operation_id != request.context.operation_id ||
        !(receipt.scope == request.context.scope) ||
        receipt.observed_at_unix_seconds < request.context.issued_at_unix_seconds ||
        receipt.observed_at_unix_seconds > now_unix_seconds)
        return MakeError(AdapterErrorCode::InvalidRequest,
            "receipt identity, version, scope, or observation time does not match the request");

    if (static_cast<std::uint8_t>(receipt.outcome) >
            static_cast<std::uint8_t>(AdapterOutcome::Indeterminate) ||
        static_cast<std::uint8_t>(receipt.dispatch_state) >
            static_cast<std::uint8_t>(AdapterDispatchState::Unknown))
        return MakeError(AdapterErrorCode::InvalidRequest,
            "receipt outcome or dispatch state is outside the contract enum");

    if (!IsSha256(receipt.result_sha256) || receipt.evidence.empty())
        return MakeError(AdapterErrorCode::EvidenceInvalid,
            "receipt requires a result digest and timestamped evidence");

    for (const auto& evidence : receipt.evidence)
    {
        if (!ValidEvidence(evidence) ||
            evidence.observed_at_unix_seconds < request.context.issued_at_unix_seconds ||
            evidence.observed_at_unix_seconds > now_unix_seconds)
            return MakeError(AdapterErrorCode::EvidenceInvalid,
                "receipt evidence is malformed or outside the request observation window");
    }

    switch (receipt.outcome)
    {
    case AdapterOutcome::Rejected:
        if (receipt.dispatch_state != AdapterDispatchState::NotDispatched)
            return MakeError(AdapterErrorCode::InvalidRequest,
                "rejected receipts must prove that dispatch did not occur");
        break;
    case AdapterOutcome::Accepted:
    case AdapterOutcome::Succeeded:
        if (receipt.dispatch_state != AdapterDispatchState::Dispatched)
            return MakeError(AdapterErrorCode::InvalidRequest,
                "accepted and succeeded receipts must report dispatched state");
        break;
    case AdapterOutcome::Failed:
        break;
    case AdapterOutcome::Indeterminate:
        if (receipt.dispatch_state != AdapterDispatchState::Unknown)
            return MakeError(AdapterErrorCode::OutcomeUnknown,
                "indeterminate outcomes must preserve unknown dispatch state");
        break;
    }
    return MakeError(AdapterErrorCode::Ok, "");
}

AdapterConformanceReport ValidateAdapterConformance(
    const AdapterDescriptor& descriptor,
    const AdapterHealthReport& health,
    AdapterKind reported_kind,
    const AdapterTrustRecord& trust,
    std::uint64_t now_unix_seconds,
    bool allow_test_only)
{
    AdapterConformanceReport report;
    auto add = [&](AdapterError error) {
        if (!error.Ok())
            report.errors.push_back(std::move(error));
    };

    if (reported_kind != descriptor.kind)
        add(MakeError(AdapterErrorCode::InvalidDescriptor,
            "adapter interface kind does not match its descriptor"));

    add(ValidateAdapterDescriptor(descriptor, now_unix_seconds));

    if (descriptor.test_only && !allow_test_only)
        add(MakeError(AdapterErrorCode::Untrusted,
            "test-only adapter is not permitted by this conformance profile"));

    if (trust.adapter_id != descriptor.adapter_id ||
        trust.descriptor_sha256 != ComputeAdapterDescriptorSha256(descriptor) ||
        trust.generation == 0 || trust.owner_decision_ref.empty() ||
        trust.enrolled_at_unix_seconds == 0 ||
        trust.updated_at_unix_seconds < trust.enrolled_at_unix_seconds ||
        trust.updated_at_unix_seconds > now_unix_seconds ||
        trust.trust_reference != ComputeAdapterTrustReference(
            trust.adapter_id, trust.generation, trust.descriptor_sha256))
        add(MakeError(AdapterErrorCode::Untrusted,
            "descriptor does not match an independent Core trust pin"));
    else
    {
        if (trust.revocation != AdapterRevocationState::Active)
        {
            const auto code = trust.revocation == AdapterRevocationState::Expired
                ? AdapterErrorCode::Expired : AdapterErrorCode::Revoked;
            add(MakeError(code, "adapter trust is not active"));
        }
        else if (trust.expires_at_unix_seconds <= now_unix_seconds)
            add(MakeError(AdapterErrorCode::Expired, "adapter trust pin has expired"));

        if (descriptor.version.contract_major != trust.minimum_contract_major ||
            descriptor.version.contract_minor < trust.minimum_contract_minor)
            add(MakeError(AdapterErrorCode::VersionMismatch,
                "adapter contract version is below the Core-pinned minimum"));
    }

    if (health.state != AdapterHealthState::Healthy ||
        health.observed_at_unix_seconds == 0 ||
        health.observed_at_unix_seconds > now_unix_seconds ||
        health.evidence.empty())
        add(MakeError(AdapterErrorCode::Unavailable,
            "conformant adapters must report healthy status with timestamped evidence"));

    for (const auto& evidence : health.evidence)
    {
        if (!ValidEvidence(evidence) || evidence.observed_at_unix_seconds > now_unix_seconds)
        {
            add(MakeError(AdapterErrorCode::EvidenceInvalid,
                "health evidence is missing, malformed, or future-dated"));
            break;
        }
    }

    report.conformant = report.errors.empty();
    return report;
}

AdapterConformanceReport ValidateAdapterConformance(
    const AdapterProvider& provider,
    const AdapterTrustRecord& trust,
    std::uint64_t now_unix_seconds,
    bool allow_test_only)
{
    try
    {
        const auto descriptor = provider.Describe();
        const auto health = provider.Health();
        return ValidateAdapterConformance(
            descriptor, health, provider.Kind(), trust, now_unix_seconds, allow_test_only);
    }
    catch (...)
    {
        AdapterConformanceReport report;
        report.errors.push_back(MakeError(AdapterErrorCode::ProviderFailure,
            "adapter threw while reporting descriptor or health"));
        return report;
    }
}

AdapterError ValidateAdapterProviderRequest(
    const AdapterProvider& provider,
    const AdapterTrustRecord& trust,
    const AdapterOperationRequest& request,
    std::uint64_t now_unix_seconds,
    bool allow_test_only)
{
    const auto conformance = ValidateAdapterConformance(
        provider, trust, now_unix_seconds, allow_test_only);
    if (!conformance.conformant)
        return conformance.errors.empty()
            ? MakeError(AdapterErrorCode::Unavailable,
                "adapter did not satisfy the conformance preflight")
            : conformance.errors.front();

    return ValidateAdapterInvocation(
        provider.Describe(), trust, request, now_unix_seconds);
}

const char* ToString(AdapterKind value) noexcept
{
    switch (value)
    {
    case AdapterKind::HostPlatform: return "host_platform";
    case AdapterKind::Application: return "application";
    case AdapterKind::WorkspaceRuntime: return "workspace_runtime";
    case AdapterKind::HardwareService: return "hardware_service";
    }
    return "unknown";
}

const char* ToString(AdapterPermission value) noexcept
{
    switch (value)
    {
    case AdapterPermission::Observe: return "observe";
    case AdapterPermission::Read: return "read";
    case AdapterPermission::Mutate: return "mutate";
    case AdapterPermission::Execute: return "execute";
    case AdapterPermission::Administer: return "administer";
    case AdapterPermission::Destroy: return "destroy";
    }
    return "unknown";
}

const char* ToString(AdapterHealthState value) noexcept
{
    switch (value)
    {
    case AdapterHealthState::Unknown: return "unknown";
    case AdapterHealthState::Healthy: return "healthy";
    case AdapterHealthState::Degraded: return "degraded";
    case AdapterHealthState::Offline: return "offline";
    }
    return "unknown";
}

const char* ToString(AdapterRevocationState value) noexcept
{
    switch (value)
    {
    case AdapterRevocationState::Unknown: return "unknown";
    case AdapterRevocationState::Active: return "active";
    case AdapterRevocationState::Suspended: return "suspended";
    case AdapterRevocationState::Revoked: return "revoked";
    case AdapterRevocationState::Expired: return "expired";
    }
    return "unknown";
}

const char* ToString(AdapterErrorCode value) noexcept
{
    switch (value)
    {
    case AdapterErrorCode::Ok: return "ok";
    case AdapterErrorCode::InvalidDescriptor: return "invalid_descriptor";
    case AdapterErrorCode::InvalidRequest: return "invalid_request";
    case AdapterErrorCode::Unavailable: return "unavailable";
    case AdapterErrorCode::UnsupportedOperation: return "unsupported_operation";
    case AdapterErrorCode::MissingAuthorization: return "missing_authorization";
    case AdapterErrorCode::PermissionDenied: return "permission_denied";
    case AdapterErrorCode::ScopeMismatch: return "scope_mismatch";
    case AdapterErrorCode::Untrusted: return "untrusted";
    case AdapterErrorCode::Revoked: return "revoked";
    case AdapterErrorCode::Expired: return "expired";
    case AdapterErrorCode::Stale: return "stale";
    case AdapterErrorCode::VersionMismatch: return "version_mismatch";
    case AdapterErrorCode::EvidenceInvalid: return "evidence_invalid";
    case AdapterErrorCode::AuditUnavailable: return "audit_unavailable";
    case AdapterErrorCode::ProviderFailure: return "provider_failure";
    case AdapterErrorCode::OutcomeUnknown: return "outcome_unknown";
    case AdapterErrorCode::DigestFailure: return "digest_failure";
    case AdapterErrorCode::AmbiguousProvider: return "ambiguous_provider";
    case AdapterErrorCode::CapabilityDenied: return "capability_denied";
    case AdapterErrorCode::GovernanceDenied: return "governance_denied";
    case AdapterErrorCode::Conflict: return "conflict";
    case AdapterErrorCode::StorageFailure: return "storage_failure";
    }
    return "unknown";
}

} // namespace sovereign::adapters
