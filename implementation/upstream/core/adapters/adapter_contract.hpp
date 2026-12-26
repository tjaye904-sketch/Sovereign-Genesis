#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <variant>
#include <vector>

namespace sovereign::adapters
{

enum class AdapterKind : std::uint8_t
{
    HostPlatform = 0,
    Application,
    WorkspaceRuntime,
    HardwareService
};

enum class AdapterPermission : std::uint8_t
{
    Observe = 0,
    Read,
    Mutate,
    Execute,
    Administer,
    Destroy
};

enum class AdapterHealthState : std::uint8_t
{
    Unknown = 0,
    Healthy,
    Degraded,
    Offline
};

enum class AdapterRevocationState : std::uint8_t
{
    Unknown = 0,
    Active,
    Suspended,
    Revoked,
    Expired
};

enum class AdapterOutcome : std::uint8_t
{
    Rejected = 0,
    Accepted,
    Succeeded,
    Failed,
    Indeterminate
};

enum class AdapterDispatchState : std::uint8_t
{
    NotDispatched = 0,
    Dispatched,
    Unknown
};

enum class AdapterErrorCode : std::uint8_t
{
    Ok = 0,
    InvalidDescriptor,
    InvalidRequest,
    Unavailable,
    AmbiguousProvider,
    UnsupportedOperation,
    MissingAuthorization,
    PermissionDenied,
    ScopeMismatch,
    Untrusted,
    Revoked,
    Expired,
    Stale,
    VersionMismatch,
    EvidenceInvalid,
    AuditUnavailable,
    ProviderFailure,
    OutcomeUnknown,
    DigestFailure,
    CapabilityDenied,
    GovernanceDenied,
    Conflict,
    StorageFailure
};

struct AdapterError
{
    AdapterErrorCode code{AdapterErrorCode::InvalidRequest};
    AdapterDispatchState dispatch_state{AdapterDispatchState::NotDispatched};
    bool retryable{false};
    std::string detail;

    [[nodiscard]] bool Ok() const noexcept
    {
        return code == AdapterErrorCode::Ok;
    }
};

struct AdapterVersion
{
    std::uint16_t contract_major{1};
    std::uint16_t contract_minor{0};
    std::uint32_t protocol_version{1};
    std::string implementation_version;
};

struct AdapterScope
{
    std::string principal_id;
    std::string workspace_id;
    std::string resource_type;
    std::string resource_id;
    std::string access_scope;

    bool operator==(const AdapterScope&) const = default;
};

struct AdapterEvidence
{
    std::string reference;
    std::string sha256;
    std::string provenance;
    std::uint64_t observed_at_unix_seconds{0};
};

struct AdapterOperationContract
{
    std::string operation_id;
    AdapterPermission permission{AdapterPermission::Read};
    bool owner_approval_required{true};
    bool idempotent{false};
    // Exact provider action authorized by this operation identifier.
    std::string payload_action;
};

struct AdapterDescriptor
{
    std::string adapter_id;
    AdapterKind kind{AdapterKind::HostPlatform};
    AdapterVersion version;
    std::vector<AdapterOperationContract> operations;
    std::vector<AdapterScope> scopes;
    std::vector<AdapterEvidence> evidence;
    std::uint64_t expires_at_unix_seconds{0};
    bool test_only{false};
};

struct AdapterHealthReport
{
    AdapterHealthState state{AdapterHealthState::Unknown};
    std::uint64_t observed_at_unix_seconds{0};
    std::vector<AdapterEvidence> evidence;
    std::string detail;
};

// Trust is Core-owned. Adapter-supplied descriptors are untrusted until their
// canonical digest and version are matched to this independently resolved pin.
struct AdapterTrustRecord
{
    std::string adapter_id;
    std::string descriptor_sha256;
    std::string trust_reference;
    std::uint16_t minimum_contract_major{1};
    std::uint16_t minimum_contract_minor{0};
    AdapterRevocationState revocation{AdapterRevocationState::Unknown};
    std::uint64_t expires_at_unix_seconds{0};
    std::uint64_t generation{0};
    std::string owner_decision_ref;
    std::uint64_t enrolled_at_unix_seconds{0};
    std::uint64_t updated_at_unix_seconds{0};
};

struct AdapterRequestContext
{
    std::string request_id;
    std::string requester_id;
    AdapterScope scope;
    std::string operation_id;
    std::vector<AdapterPermission> permissions;
    std::string capability_decision_ref;
    std::string governance_decision_ref;
    std::string authorization_digest;
    std::string policy_version;
    std::string provider_trust_ref;
    std::string idempotency_key;
    std::string payload_sha256;
    std::uint64_t issued_at_unix_seconds{0};
    std::uint64_t expires_at_unix_seconds{0};
};

struct HostPlatformOperation
{
    std::string host_resource_id;
    std::string action;
};

struct ApplicationOperation
{
    std::string application_id;
    std::string action;
};

struct WorkspaceRuntimeOperation
{
    std::string workspace_id;
    std::string runtime_instance_id;
    std::string action;
};

struct HardwareServiceOperation
{
    std::string device_or_service_id;
    std::string action;
};

using AdapterOperationPayload = std::variant<
    HostPlatformOperation,
    ApplicationOperation,
    WorkspaceRuntimeOperation,
    HardwareServiceOperation>;

struct AdapterOperationRequest
{
    AdapterRequestContext context;
    AdapterOperationPayload payload;
};

struct AdapterReceipt
{
    std::string adapter_id;
    AdapterVersion adapter_version;
    std::string request_id;
    std::string operation_id;
    AdapterScope scope;
    AdapterOutcome outcome{AdapterOutcome::Indeterminate};
    AdapterDispatchState dispatch_state{AdapterDispatchState::Unknown};
    std::string result_sha256;
    std::vector<AdapterEvidence> evidence;
    std::uint64_t observed_at_unix_seconds{0};
};

using AdapterResult = std::expected<AdapterReceipt, AdapterError>;

class AdapterProvider
{
public:
    virtual ~AdapterProvider() = default;

    [[nodiscard]] virtual AdapterKind Kind() const noexcept = 0;
    [[nodiscard]] virtual AdapterDescriptor Describe() const = 0;
    [[nodiscard]] virtual AdapterHealthReport Health() const = 0;
    // Invoke must consume only Core-issued authorization/trust references. An
    // adapter may not grant permissions, approve governance, or self-pin trust.
    // Uncertain post-dispatch outcomes must be reported as Indeterminate/Unknown.
    [[nodiscard]] virtual AdapterResult Invoke(
        const AdapterOperationRequest& request) = 0;
};

class HostPlatformAdapter : public AdapterProvider
{
public:
    [[nodiscard]] AdapterKind Kind() const noexcept final
    {
        return AdapterKind::HostPlatform;
    }
};

class ApplicationAdapter : public AdapterProvider
{
public:
    [[nodiscard]] AdapterKind Kind() const noexcept final
    {
        return AdapterKind::Application;
    }
};

class WorkspaceRuntimeAdapter : public AdapterProvider
{
public:
    [[nodiscard]] AdapterKind Kind() const noexcept final
    {
        return AdapterKind::WorkspaceRuntime;
    }
};

class HardwareServiceAdapter : public AdapterProvider
{
public:
    [[nodiscard]] AdapterKind Kind() const noexcept final
    {
        return AdapterKind::HardwareService;
    }
};

class AdapterTrustRegistry
{
public:
    virtual ~AdapterTrustRegistry() = default;

    // In-memory/test registries default to non-durable. Core persistence
    // implementations explicitly advertise durable trust state.
    [[nodiscard]] virtual bool Durable() const noexcept { return false; }

    [[nodiscard]] virtual std::expected<AdapterTrustRecord, AdapterError>
    Resolve(const std::string& adapter_id) const = 0;
    [[nodiscard]] virtual std::expected<std::vector<AdapterTrustRecord>, AdapterError>
    List() const = 0;
};

struct AdapterConformanceReport
{
    bool conformant{false};
    std::vector<AdapterError> errors;
};

[[nodiscard]] std::string ComputeAdapterDescriptorSha256(
    const AdapterDescriptor& descriptor);

[[nodiscard]] std::string ComputeAdapterTrustReference(
    const std::string& adapter_id,
    std::uint64_t generation,
    const std::string& descriptor_sha256);

[[nodiscard]] AdapterError ValidateAdapterDescriptor(
    const AdapterDescriptor& descriptor,
    std::uint64_t now_unix_seconds);

[[nodiscard]] AdapterError ValidateAdapterInvocation(
    const AdapterDescriptor& descriptor,
    const AdapterTrustRecord& trust,
    const AdapterOperationRequest& request,
    std::uint64_t now_unix_seconds);

[[nodiscard]] AdapterError ValidateAdapterReceipt(
    const AdapterDescriptor& descriptor,
    const AdapterOperationRequest& request,
    const AdapterReceipt& receipt,
    std::uint64_t now_unix_seconds);

[[nodiscard]] AdapterConformanceReport ValidateAdapterConformance(
    const AdapterDescriptor& descriptor,
    const AdapterHealthReport& health,
    AdapterKind reported_kind,
    const AdapterTrustRecord& trust,
    std::uint64_t now_unix_seconds,
    bool allow_test_only = false);

[[nodiscard]] AdapterConformanceReport ValidateAdapterConformance(
    const AdapterProvider& provider,
    const AdapterTrustRecord& trust,
    std::uint64_t now_unix_seconds,
    bool allow_test_only = false);

[[nodiscard]] AdapterError ValidateAdapterProviderRequest(
    const AdapterProvider& provider,
    const AdapterTrustRecord& trust,
    const AdapterOperationRequest& request,
    std::uint64_t now_unix_seconds,
    bool allow_test_only = false);

[[nodiscard]] const char* ToString(AdapterKind value) noexcept;
[[nodiscard]] const char* ToString(AdapterPermission value) noexcept;
[[nodiscard]] const char* ToString(AdapterHealthState value) noexcept;
[[nodiscard]] const char* ToString(AdapterRevocationState value) noexcept;
[[nodiscard]] const char* ToString(AdapterErrorCode value) noexcept;

} // namespace sovereign::adapters
