#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace sovereign::workspace_runtime
{

enum class RuntimeOperation : std::uint8_t
{
    Invalid = 0,
    ProbeProvider = 1,
    Provision,
    Start,
    Stop,
    Restart,
    Suspend,
    InspectInstance,
    Execute,
    Snapshot,
    Restore,
    Destroy
};

enum class RuntimeOutcome : std::uint8_t
{
    Accepted = 1,
    Running,
    Succeeded,
    Failed,
    Unknown,
    Rejected
};

enum class RuntimeInstanceState : std::uint8_t
{
    Unknown = 0,
    Created,
    Stopped,
    Starting,
    Running,
    Suspended,
    Stopping,
    Failed,
    Destroyed
};

enum class ProviderHealthState : std::uint8_t
{
    Unknown = 0,
    Healthy,
    Degraded,
    Offline
};

enum class RuntimeProviderError : std::uint8_t
{
    Ok = 0,
    Unavailable,
    InvalidRequest,
    MissingAuthorization,
    UnsupportedOperation,
    SessionExpired,
    UnknownProvider,
    UnknownProviderKey,
    SignatureInvalid,
    ContextMismatch,
    TimestampInvalid,
    ReplayDetected,
    SequenceRegression,
    TestProviderNotAllowed,
    TrustStoreNotDurable,
    ReplayGuardNotDurable,
    ProviderRejected,
    GovernanceDenied,
    CapabilityDenied,
    ProviderDescriptorMismatch,
    AuditUnavailable,
    SessionNotFound,
    SessionRevoked,
    SessionMismatch,
    SessionRegistrationFailed
};

const char* ToString(RuntimeOperation value) noexcept;
const char* ToString(RuntimeOutcome value) noexcept;
const char* ToString(RuntimeInstanceState value) noexcept;
const char* ToString(ProviderHealthState value) noexcept;
const char* ToString(RuntimeProviderError value) noexcept;

struct ProviderDescriptor
{
    std::string provider_id;
    std::string provider_version;
    std::uint32_t protocol_version{1};
    std::vector<std::string> supported_substrates;
    std::vector<RuntimeOperation> supported_operations;
    bool test_only{false};
};

struct ProviderHandshakeChallenge
{
    std::string challenge_id;
    std::string session_id;
    std::string session_nonce;
    std::string core_host_id;
    std::string provider_id;
    std::string provider_version;
    std::uint32_t protocol_version{1};
    std::string descriptor_digest;
    std::uint64_t issued_at_unix{0};
    std::uint64_t expires_at_unix{0};
};

struct ProviderHandshakeResponse
{
    ProviderDescriptor descriptor;
    std::string challenge_id;
    std::string session_id;
    std::string session_nonce;
    std::string core_host_id;
    std::string signing_key_id;
    std::uint64_t responded_at_unix{0};
    std::array<std::uint8_t, 64> signature{};
};

std::string ProviderDescriptorDigest(const ProviderDescriptor& descriptor);
std::string CanonicalProviderHandshakeMessage(
    const ProviderHandshakeChallenge& challenge,
    const ProviderHandshakeResponse& response);

// A session is issued by Core only after the provider signs a fresh challenge
// with a currently trusted Ed25519 key.
struct ProviderSession
{
    std::string provider_id;
    std::string provider_version;
    std::string core_host_id;
    std::string session_id;
    std::string session_nonce;
    std::string signing_key_id;
    std::uint64_t issued_at_unix{0};
    std::uint64_t expires_at_unix{0};
};

struct ProviderSessionRecord
{
    std::string provider_id;
    std::string provider_version;
    std::string core_host_id;
    std::string session_id;
    std::string signing_key_id;
    std::string session_nonce_digest;
    std::uint64_t issued_at_unix{0};
    std::uint64_t expires_at_unix{0};
    std::uint64_t revoked_at_unix{0};
};

std::string ProviderSessionNonceDigest(const ProviderSession& session);

struct RuntimeAuthorizationEvidence
{
    // References to a verified Core Governance decision and request-scoped
    // CapabilityGate evaluation. The provider never creates or approves them.
    std::string owner_decision_id;
    std::string capability_decision_id;
    std::string authorization_digest;
};

struct ProviderRequestContext
{
    std::string request_id;
    std::string idempotency_key;
    std::string core_nonce;
    std::string core_host_id;
    std::string workspace_id_hex;
    std::string workspace_slug;
    std::string substrate;
    std::string runtime_instance_id;
    std::uint64_t instance_generation{0};
    std::string image_digest;
    std::string profile_digest;
    std::string policy_digest;
    std::string request_payload_digest;
    std::string resource_policy_digest;
    std::string isolation_policy_digest;
    std::uint64_t issued_at_unix{0};
    std::uint64_t expires_at_unix{0};
    RuntimeAuthorizationEvidence authorization;
};

struct ProbeProviderRequest {};
struct ProvisionRequest
{
    std::string resource_profile_id;
};
struct StartRequest {};
struct StopRequest {};
struct RestartRequest {};
struct SuspendRequest {};
struct InspectInstanceRequest {};
struct ExecuteRequest
{
    std::string task_id;
    std::string task_digest;
    std::string capability_id;
    std::string working_directory_relative;
    std::vector<std::string> arguments;
    std::uint32_t timeout_ms{0};
};
struct SnapshotRequest
{
    std::string snapshot_id;
    std::string data_manifest_digest;
};
struct RestoreRequest
{
    std::string snapshot_id;
    std::string data_manifest_digest;
    std::uint64_t target_generation{0};
};
struct DestroyRequest
{
    std::string retention_decision_id;
    std::string recovery_evidence_digest;
};

using RuntimeRequestPayload = std::variant<
    ProbeProviderRequest,
    ProvisionRequest,
    StartRequest,
    StopRequest,
    RestartRequest,
    SuspendRequest,
    InspectInstanceRequest,
    ExecuteRequest,
    SnapshotRequest,
    RestoreRequest,
    DestroyRequest>;

struct RuntimeOperationRequest
{
    ProviderRequestContext context;
    RuntimeRequestPayload payload;
};

RuntimeOperation OperationOf(const RuntimeRequestPayload& payload) noexcept;
std::string ComputeRuntimeRequestPayloadDigest(const RuntimeRequestPayload& payload);
std::string ComputeRuntimeExecutionTaskDigest(
    const std::string& task_id, const std::string& capability_id,
    const std::string& working_directory_relative,
    const std::vector<std::string>& arguments, std::uint32_t timeout_ms);
std::string ComputeRuntimeExecutionResultDigest(std::int32_t exit_status, const std::string& stdout_data);
RuntimeProviderError ValidateRuntimeRequest(const RuntimeOperationRequest& request);

struct ProviderReceipt
{
    std::uint32_t schema_version{1};
    std::string provider_id;
    std::string provider_version;
    std::string provider_session_id;
    std::string provider_session_nonce;
    std::string core_host_id;
    std::string workspace_id_hex;
    std::string workspace_slug;
    std::string substrate;
    std::string runtime_instance_id;
    std::uint64_t instance_generation{0};
    RuntimeOperation operation{RuntimeOperation::ProbeProvider};
    RuntimeOutcome outcome{RuntimeOutcome::Unknown};
    RuntimeInstanceState observed_state{RuntimeInstanceState::Unknown};
    ProviderHealthState provider_health{ProviderHealthState::Unknown};
    std::string request_id;
    std::string idempotency_key;
    std::string core_nonce;
    std::string authorization_digest;
    std::string request_payload_digest;
    std::uint64_t provider_sequence{0};
    std::uint64_t observed_at_unix{0};
    std::string image_digest;
    std::string profile_digest;
    std::string policy_digest;
    std::string observed_resource_policy_digest;
    std::string observed_isolation_policy_digest;
    std::optional<std::int32_t> exit_status;
    std::string result_digest;
    std::string snapshot_manifest_digest;
    std::string signature_algorithm{"Ed25519"};
    std::string signing_key_id;
    std::array<std::uint8_t, 64> signature{};
    bool test_only{false};
};

struct ProviderCallResult
{
    RuntimeProviderError error{RuntimeProviderError::Unavailable};
    ProviderReceipt receipt{};
    // Unsigned transport payload; Core verifies it against the signed receipt digest.
    std::string result_output;
    [[nodiscard]] bool Ok() const noexcept { return error == RuntimeProviderError::Ok; }
};

struct WorkspaceRuntimeBackendInfo
{
    std::string image_digest;
    std::string resource_policy_digest;
    std::string isolation_policy_digest;
    std::uint16_t cpu_limit{0};
    std::uint32_t memory_limit_mb{0};
    std::uint16_t process_limit{0};
    std::uint32_t storage_limit_gib{0};
};

class WorkspaceRuntimeProvider
{
public:
    virtual ~WorkspaceRuntimeProvider() = default;
    // Provider-supplied metadata is untrusted until compared with a Core/owner-pinned descriptor.
    [[nodiscard]] virtual ProviderDescriptor InspectProvider() const = 0;
    // Activation binding is deliberately explicit. Providers that cannot expose
    // a stable signing-key/catalog binding cannot be activated through Core.
    [[nodiscard]] virtual std::string ActivationSigningKeyId() const { return {}; }
    [[nodiscard]] virtual std::string ActivationCatalogDigest() const { return {}; }
    [[nodiscard]] virtual RuntimeProviderError DescribeWorkspaceBackend(
        const std::string& workspace_slug, const std::string& substrate,
        WorkspaceRuntimeBackendInfo& info) const
    {
        (void)workspace_slug;
        (void)substrate;
        (void)info;
        return RuntimeProviderError::UnsupportedOperation;
    }
    virtual ProviderHandshakeResponse Handshake(const ProviderHandshakeChallenge& challenge) = 0;
    virtual ProviderCallResult Submit(
        const ProviderSession& session,
        const RuntimeOperationRequest& request) = 0;
};

struct ProviderPublicKey
{
    std::string provider_id;
    std::string key_id;
    std::array<std::uint8_t, 32> ed25519_public_key{};
};

class ProviderTrustStore
{
public:
    virtual ~ProviderTrustStore() = default;
    [[nodiscard]] virtual bool Resolve(
        const std::string& provider_id,
        const std::string& key_id,
        ProviderPublicKey& result) const = 0;
    // Durable means Core-owned persistence with key and descriptor lifecycle plus crash-safe reads.
    [[nodiscard]] virtual bool Durable() const noexcept = 0;
};

// Mutable trust operations are exposed only to the Core trust manager. Provider
// metadata can never add or rotate its own key.
class ProviderTrustRegistry : public ProviderTrustStore
{
public:
    [[nodiscard]] virtual bool TrustKey(const ProviderPublicKey& key) = 0;
    [[nodiscard]] virtual bool RotateKey(
        const std::string& provider_id,
        const std::string& old_key_id,
        const ProviderPublicKey& replacement,
        std::uint64_t rotated_at_unix) = 0;
    [[nodiscard]] virtual bool RevokeKey(
        const std::string& provider_id,
        const std::string& key_id,
        std::uint64_t revoked_at_unix) = 0;
    [[nodiscard]] virtual bool PinDescriptor(
        const ProviderDescriptor& descriptor,
        std::uint64_t pinned_at_unix) = 0;
    [[nodiscard]] virtual bool ReplaceDescriptor(
        const std::string& provider_id,
        const std::string& expected_current_digest,
        const ProviderDescriptor& replacement,
        std::uint64_t replaced_at_unix) = 0;
    [[nodiscard]] virtual bool RevokeDescriptor(
        const std::string& provider_id,
        const std::string& expected_current_digest,
        std::uint64_t revoked_at_unix) = 0;
    [[nodiscard]] virtual bool ResolveDescriptor(
        const std::string& provider_id,
        ProviderDescriptor& descriptor,
        std::string& descriptor_digest) const = 0;
    [[nodiscard]] virtual bool RegisterSession(const ProviderSession& session) = 0;
    [[nodiscard]] virtual bool ResolveSession(
        const std::string& session_id,
        ProviderSessionRecord& session_record) const = 0;
    [[nodiscard]] virtual bool RevokeSession(
        const std::string& provider_id,
        const std::string& session_id,
        std::uint64_t revoked_at_unix) = 0;
};

class ProviderReceiptReplayGuard
{
public:
    virtual ~ProviderReceiptReplayGuard() = default;
    virtual RuntimeProviderError Accept(const ProviderReceipt& receipt) = 0;
    // Durable means atomic, crash-safe nonce/request/idempotency and sequence persistence.
    [[nodiscard]] virtual bool Durable() const noexcept = 0;
};

struct ReceiptVerificationPolicy
{
    // Production default is false. Tests must opt in explicitly to test-only providers.
    bool allow_test_provider{false};
    bool allow_ephemeral_trust_store{false};
    bool allow_ephemeral_replay_guard{false};
    std::uint64_t max_clock_skew_seconds{5};
};

std::string CanonicalReceiptMessage(const ProviderReceipt& receipt);

class Ed25519ProviderReceiptVerifier
{
public:
    RuntimeProviderError Verify(
        const ProviderDescriptor& trusted_descriptor,
        const ProviderSession& session,
        const RuntimeOperationRequest& request,
        const ProviderReceipt& receipt,
        const ProviderTrustStore& trust_store,
        ProviderReceiptReplayGuard& replay_guard,
        std::uint64_t now_unix,
        ReceiptVerificationPolicy policy = {}) const;
};

} // namespace sovereign::workspace_runtime
