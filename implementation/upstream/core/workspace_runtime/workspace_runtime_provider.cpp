#include "workspace_runtime_provider.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <memory>
#include <type_traits>

#include <openssl/evp.h>

namespace sovereign::workspace_runtime
{
namespace
{

void AppendU32(std::string& output, std::uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        output.push_back(static_cast<char>((value >> shift) & 0xffU));
}

void AppendU64(std::string& output, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8)
        output.push_back(static_cast<char>((value >> shift) & 0xffU));
}

void AppendString(std::string& output, const std::string& value)
{
    AppendU32(output, static_cast<std::uint32_t>(value.size()));
    output.append(value);
}

void AppendOptionalI32(std::string& output, const std::optional<std::int32_t>& value)
{
    output.push_back(value.has_value() ? '\x01' : '\x00');
    if (value.has_value())
        AppendU32(output, static_cast<std::uint32_t>(*value));
}

bool IsHex(const std::string& value, std::size_t expected_size)
{
    return value.size() == expected_size && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

bool IsSha256Digest(const std::string& value)
{
    constexpr const char* prefix = "sha256:";
    return value.rfind(prefix, 0) == 0 && IsHex(value.substr(7), 64);
}

bool IsOptionalSha256Digest(const std::string& value)
{
    return value.empty() || IsSha256Digest(value);
}

bool IsValidOutcome(RuntimeOutcome value)
{
    return value >= RuntimeOutcome::Accepted && value <= RuntimeOutcome::Rejected;
}

bool IsValidInstanceState(RuntimeInstanceState value)
{
    return value <= RuntimeInstanceState::Destroyed;
}

bool IsValidProviderHealth(ProviderHealthState value)
{
    return value <= ProviderHealthState::Offline;
}

bool IsBounded(const std::string& value, std::size_t maximum, bool allow_empty = false)
{
    return (allow_empty || !value.empty()) && value.size() <= maximum && value.find('\0') == std::string::npos;
}

bool IsSubstrate(const std::string& value)
{
    return IsBounded(value, 64) && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    });
}

bool ExceedsWithSkew(std::uint64_t observed, std::uint64_t deadline, std::uint64_t skew)
{
    return observed > deadline && observed - deadline > skew;
}

bool FutureBeyondSkew(std::uint64_t observed, std::uint64_t now, std::uint64_t skew)
{
    return observed > now && observed - now > skew;
}

bool IsWorkspaceSlug(const std::string& value)
{
    if (value.empty() || value.size() > 63 || value.front() == '-' || value.back() == '-')
        return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    });
}

bool IsPortableRelativePath(const std::string& value)
{
    if (value.empty() || value.size() > 240 || value.front() == '/' || value.front() == '~' ||
        value.find('\\') != std::string::npos || value.find(':') != std::string::npos ||
        value.find('\0') != std::string::npos)
        return false;
    std::size_t start = 0;
    while (start <= value.size())
    {
        const auto end = value.find('/', start);
        const auto segment = value.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (segment.empty() || segment == "." || segment == "..")
            return false;
        if (end == std::string::npos)
            break;
        start = end + 1;
    }
    return true;
}

std::string CanonicalRuntimePayloadMessage(const RuntimeRequestPayload& payload)
{
    std::string output;
    output.reserve(512);
    AppendString(output, "sovereign-workspace-runtime-request-v1");
    AppendU32(output, static_cast<std::uint32_t>(OperationOf(payload)));
    std::visit([&output](const auto& request) {
        using T = std::decay_t<decltype(request)>;
        if constexpr (std::is_same_v<T, ProvisionRequest>)
            AppendString(output, request.resource_profile_id);
        else if constexpr (std::is_same_v<T, ExecuteRequest>)
        {
            AppendString(output, request.task_id);
            AppendString(output, request.task_digest);
            AppendString(output, request.capability_id);
            AppendString(output, request.working_directory_relative);
            AppendU32(output, static_cast<std::uint32_t>(request.arguments.size()));
            for (const auto& argument : request.arguments)
                AppendString(output, argument);
            AppendU32(output, request.timeout_ms);
        }
        else if constexpr (std::is_same_v<T, SnapshotRequest>)
        {
            AppendString(output, request.snapshot_id);
            AppendString(output, request.data_manifest_digest);
        }
        else if constexpr (std::is_same_v<T, RestoreRequest>)
        {
            AppendString(output, request.snapshot_id);
            AppendString(output, request.data_manifest_digest);
            AppendU64(output, request.target_generation);
        }
        else if constexpr (std::is_same_v<T, DestroyRequest>)
        {
            AppendString(output, request.retention_decision_id);
            AppendString(output, request.recovery_evidence_digest);
        }
    }, payload);
    return output;
}

bool HasOperation(const ProviderDescriptor& descriptor, RuntimeOperation operation)
{
    return std::find(descriptor.supported_operations.begin(), descriptor.supported_operations.end(), operation) !=
        descriptor.supported_operations.end();
}

bool IsMutating(RuntimeOperation operation)
{
    return operation != RuntimeOperation::ProbeProvider && operation != RuntimeOperation::InspectInstance;
}

bool ValidSuccessfulState(const ProviderReceipt& receipt)
{
    switch (receipt.operation)
    {
        case RuntimeOperation::Invalid:
            return false;
        case RuntimeOperation::ProbeProvider:
            return receipt.provider_health == ProviderHealthState::Healthy ||
                receipt.provider_health == ProviderHealthState::Degraded;
        case RuntimeOperation::Provision:
            return receipt.observed_state == RuntimeInstanceState::Created;
        case RuntimeOperation::Start:
        case RuntimeOperation::Restart:
            return receipt.observed_state == RuntimeInstanceState::Running;
        case RuntimeOperation::Stop:
            return receipt.observed_state == RuntimeInstanceState::Stopped;
        case RuntimeOperation::Suspend:
            return receipt.observed_state == RuntimeInstanceState::Suspended;
        case RuntimeOperation::InspectInstance:
            return receipt.observed_state != RuntimeInstanceState::Unknown;
        case RuntimeOperation::Execute:
            return receipt.exit_status.has_value() && IsSha256Digest(receipt.result_digest);
        case RuntimeOperation::Snapshot:
            return IsSha256Digest(receipt.snapshot_manifest_digest);
        case RuntimeOperation::Restore:
            return receipt.observed_state == RuntimeInstanceState::Created ||
                receipt.observed_state == RuntimeInstanceState::Stopped;
        case RuntimeOperation::Destroy:
            return receipt.observed_state == RuntimeInstanceState::Destroyed;
    }
    return false;
}

} // namespace

const char* ToString(RuntimeOperation value) noexcept
{
    switch (value)
    {
        case RuntimeOperation::Invalid: return "invalid";
        case RuntimeOperation::ProbeProvider: return "probe_provider";
        case RuntimeOperation::Provision: return "provision";
        case RuntimeOperation::Start: return "start";
        case RuntimeOperation::Stop: return "stop";
        case RuntimeOperation::Restart: return "restart";
        case RuntimeOperation::Suspend: return "suspend";
        case RuntimeOperation::InspectInstance: return "inspect_instance";
        case RuntimeOperation::Execute: return "execute";
        case RuntimeOperation::Snapshot: return "snapshot";
        case RuntimeOperation::Restore: return "restore";
        case RuntimeOperation::Destroy: return "destroy";
    }
    return "unknown";
}

const char* ToString(RuntimeOutcome value) noexcept
{
    switch (value)
    {
        case RuntimeOutcome::Accepted: return "accepted";
        case RuntimeOutcome::Running: return "running";
        case RuntimeOutcome::Succeeded: return "succeeded";
        case RuntimeOutcome::Failed: return "failed";
        case RuntimeOutcome::Unknown: return "unknown";
        case RuntimeOutcome::Rejected: return "rejected";
    }
    return "unknown";
}

const char* ToString(RuntimeInstanceState value) noexcept
{
    switch (value)
    {
        case RuntimeInstanceState::Unknown: return "unknown";
        case RuntimeInstanceState::Created: return "created";
        case RuntimeInstanceState::Stopped: return "stopped";
        case RuntimeInstanceState::Starting: return "starting";
        case RuntimeInstanceState::Running: return "running";
        case RuntimeInstanceState::Suspended: return "suspended";
        case RuntimeInstanceState::Stopping: return "stopping";
        case RuntimeInstanceState::Failed: return "failed";
        case RuntimeInstanceState::Destroyed: return "destroyed";
    }
    return "unknown";
}

const char* ToString(ProviderHealthState value) noexcept
{
    switch (value)
    {
        case ProviderHealthState::Unknown: return "unknown";
        case ProviderHealthState::Healthy: return "healthy";
        case ProviderHealthState::Degraded: return "degraded";
        case ProviderHealthState::Offline: return "offline";
    }
    return "unknown";
}

const char* ToString(RuntimeProviderError value) noexcept
{
    switch (value)
    {
        case RuntimeProviderError::Ok: return "ok";
        case RuntimeProviderError::Unavailable: return "unavailable";
        case RuntimeProviderError::InvalidRequest: return "invalid_request";
        case RuntimeProviderError::MissingAuthorization: return "missing_authorization";
        case RuntimeProviderError::UnsupportedOperation: return "unsupported_operation";
        case RuntimeProviderError::SessionExpired: return "session_expired";
        case RuntimeProviderError::UnknownProvider: return "unknown_provider";
        case RuntimeProviderError::UnknownProviderKey: return "unknown_provider_key";
        case RuntimeProviderError::SignatureInvalid: return "signature_invalid";
        case RuntimeProviderError::ContextMismatch: return "context_mismatch";
        case RuntimeProviderError::TimestampInvalid: return "timestamp_invalid";
        case RuntimeProviderError::ReplayDetected: return "replay_detected";
        case RuntimeProviderError::SequenceRegression: return "sequence_regression";
        case RuntimeProviderError::TestProviderNotAllowed: return "test_provider_not_allowed";
        case RuntimeProviderError::TrustStoreNotDurable: return "trust_store_not_durable";
        case RuntimeProviderError::ReplayGuardNotDurable: return "replay_guard_not_durable";
        case RuntimeProviderError::ProviderRejected: return "provider_rejected";
        case RuntimeProviderError::GovernanceDenied: return "governance_denied";
        case RuntimeProviderError::CapabilityDenied: return "capability_denied";
        case RuntimeProviderError::ProviderDescriptorMismatch: return "provider_descriptor_mismatch";
        case RuntimeProviderError::AuditUnavailable: return "audit_unavailable";
    case RuntimeProviderError::SessionNotFound: return "session_not_found";
    case RuntimeProviderError::SessionRevoked: return "session_revoked";
    case RuntimeProviderError::SessionMismatch: return "session_mismatch";
    case RuntimeProviderError::SessionRegistrationFailed: return "session_registration_failed";
    }
    return "unknown";
}

RuntimeOperation OperationOf(const RuntimeRequestPayload& payload) noexcept
{
    if (payload.valueless_by_exception())
        return RuntimeOperation::Invalid;
    return std::visit([](const auto& request) -> RuntimeOperation {
        using T = std::decay_t<decltype(request)>;
        if constexpr (std::is_same_v<T, ProbeProviderRequest>) return RuntimeOperation::ProbeProvider;
        if constexpr (std::is_same_v<T, ProvisionRequest>) return RuntimeOperation::Provision;
        if constexpr (std::is_same_v<T, StartRequest>) return RuntimeOperation::Start;
        if constexpr (std::is_same_v<T, StopRequest>) return RuntimeOperation::Stop;
        if constexpr (std::is_same_v<T, RestartRequest>) return RuntimeOperation::Restart;
        if constexpr (std::is_same_v<T, SuspendRequest>) return RuntimeOperation::Suspend;
        if constexpr (std::is_same_v<T, InspectInstanceRequest>) return RuntimeOperation::InspectInstance;
        if constexpr (std::is_same_v<T, ExecuteRequest>) return RuntimeOperation::Execute;
        if constexpr (std::is_same_v<T, SnapshotRequest>) return RuntimeOperation::Snapshot;
        if constexpr (std::is_same_v<T, RestoreRequest>) return RuntimeOperation::Restore;
        if constexpr (std::is_same_v<T, DestroyRequest>) return RuntimeOperation::Destroy;
        return RuntimeOperation::Invalid;
    }, payload);
}

std::string ComputeRuntimeRequestPayloadDigest(const RuntimeRequestPayload& payload)
{
    const auto message = CanonicalRuntimePayloadMessage(payload);
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(message.data(), message.size(), digest.data(), &digest_size, EVP_sha256(), nullptr) != 1 ||
        digest_size != 32)
        return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "sha256:";
    result.reserve(71);
    for (unsigned int i = 0; i < digest_size; ++i)
    {
        result.push_back(hex[digest[i] >> 4]);
        result.push_back(hex[digest[i] & 0x0f]);
    }
    return result;
}

std::string ComputeRuntimeExecutionTaskDigest(
    const std::string& task_id, const std::string& capability_id,
    const std::string& working_directory_relative,
    const std::vector<std::string>& arguments, std::uint32_t timeout_ms)
{
    std::string message;
    message.reserve(256 + arguments.size() * 64);
    AppendString(message, "sovereign-workspace-execution-task-v1");
    AppendString(message, task_id);
    AppendString(message, capability_id);
    AppendString(message, working_directory_relative);
    AppendU32(message, timeout_ms);
    AppendU32(message, static_cast<std::uint32_t>(arguments.size()));
    for (const auto& argument : arguments)
        AppendString(message, argument);
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(message.data(), message.size(), digest.data(), &digest_size, EVP_sha256(), nullptr) != 1 ||
        digest_size != 32)
        return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "sha256:";
    result.reserve(71);
    for (unsigned int i = 0; i < digest_size; ++i)
    {
        result.push_back(hex[digest[i] >> 4]);
        result.push_back(hex[digest[i] & 0x0f]);
    }
    return result;
}

std::string ComputeRuntimeExecutionResultDigest(std::int32_t exit_status, const std::string& stdout_data)
{
    std::string message;
    message.reserve(stdout_data.size() + 96);
    AppendString(message, "sovereign-workspace-execution-result-v1");
    AppendU32(message, static_cast<std::uint32_t>(exit_status));
    AppendString(message, stdout_data);
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(message.data(), message.size(), digest.data(), &digest_size, EVP_sha256(), nullptr) != 1 ||
        digest_size != 32)
        return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "sha256:";
    result.reserve(71);
    for (unsigned int i = 0; i < digest_size; ++i)
    {
        result.push_back(hex[digest[i] >> 4]);
        result.push_back(hex[digest[i] & 0x0f]);
    }
    return result;
}

RuntimeProviderError ValidateRuntimeRequest(const RuntimeOperationRequest& request)
{
    const auto& context = request.context;
    const auto operation = OperationOf(request.payload);
    if (operation == RuntimeOperation::Invalid)
        return RuntimeProviderError::InvalidRequest;
    if (!IsBounded(context.request_id, 128) || !IsBounded(context.idempotency_key, 128) ||
        !IsBounded(context.core_nonce, 128) || !IsBounded(context.core_host_id, 128) ||
        context.issued_at_unix == 0 ||
        context.expires_at_unix <= context.issued_at_unix)
        return RuntimeProviderError::InvalidRequest;

    if (operation == RuntimeOperation::ProbeProvider)
    {
        if (!context.workspace_id_hex.empty() || !context.workspace_slug.empty() ||
            !context.substrate.empty() || !context.runtime_instance_id.empty() || context.instance_generation != 0 ||
            !context.image_digest.empty() || !context.profile_digest.empty() || !context.policy_digest.empty() ||
            !context.resource_policy_digest.empty() || !context.isolation_policy_digest.empty() ||
            context.authorization.owner_decision_id.size() != 0 ||
            context.authorization.capability_decision_id.size() != 0 ||
            !context.authorization.authorization_digest.empty())
            return RuntimeProviderError::InvalidRequest;
        if (!IsSha256Digest(context.request_payload_digest) ||
            context.request_payload_digest != ComputeRuntimeRequestPayloadDigest(request.payload))
            return RuntimeProviderError::InvalidRequest;
        return RuntimeProviderError::Ok;
    }

    if (!IsHex(context.workspace_id_hex, 32) || !IsWorkspaceSlug(context.workspace_slug) ||
        !IsSubstrate(context.substrate) || !IsSha256Digest(context.image_digest) || !IsSha256Digest(context.profile_digest) ||
        !IsSha256Digest(context.policy_digest) ||
        !IsSha256Digest(context.resource_policy_digest) ||
        !IsSha256Digest(context.isolation_policy_digest))
        return RuntimeProviderError::InvalidRequest;

    if (operation == RuntimeOperation::Provision)
    {
        if (!context.runtime_instance_id.empty() || context.instance_generation != 0)
            return RuntimeProviderError::InvalidRequest;
    }
    else if (!IsBounded(context.runtime_instance_id, 128) || context.instance_generation == 0)
    {
        return RuntimeProviderError::InvalidRequest;
    }

    if (IsMutating(operation) &&
        (!IsBounded(context.authorization.owner_decision_id, 256) ||
         !IsBounded(context.authorization.capability_decision_id, 256) ||
         !IsSha256Digest(context.authorization.authorization_digest)))
        return RuntimeProviderError::MissingAuthorization;

    if (const auto* provision = std::get_if<ProvisionRequest>(&request.payload))
    {
        if (!IsBounded(provision->resource_profile_id, 128))
            return RuntimeProviderError::InvalidRequest;
    }
    else if (const auto* execute = std::get_if<ExecuteRequest>(&request.payload))
    {
        if (!IsBounded(execute->task_id, 128) || !IsSha256Digest(execute->task_digest) ||
            execute->capability_id != "workspace.runtime.execute" ||
            !IsPortableRelativePath(execute->working_directory_relative) ||
            execute->timeout_ms == 0 || execute->timeout_ms > 600000 ||
            execute->arguments.empty() || execute->arguments.size() > 64)
            return RuntimeProviderError::InvalidRequest;
        std::size_t argument_bytes = 0;
        if (std::any_of(execute->arguments.begin(), execute->arguments.end(), [&argument_bytes](const std::string& arg) {
                argument_bytes += arg.size();
                return arg.empty() || arg.size() > 512 || arg.find('\0') != std::string::npos;
            }) || argument_bytes > 2048)
            return RuntimeProviderError::InvalidRequest;
        if (execute->task_digest != ComputeRuntimeExecutionTaskDigest(
                execute->task_id, execute->capability_id, execute->working_directory_relative,
                execute->arguments, execute->timeout_ms))
            return RuntimeProviderError::InvalidRequest;
    }
    else if (const auto* snapshot = std::get_if<SnapshotRequest>(&request.payload))
    {
        if (!IsBounded(snapshot->snapshot_id, 128) || !IsSha256Digest(snapshot->data_manifest_digest))
            return RuntimeProviderError::InvalidRequest;
    }
    else if (const auto* restore = std::get_if<RestoreRequest>(&request.payload))
    {
        if (!IsBounded(restore->snapshot_id, 128) || !IsSha256Digest(restore->data_manifest_digest) ||
            restore->target_generation <= context.instance_generation)
            return RuntimeProviderError::InvalidRequest;
    }
    else if (const auto* destroy = std::get_if<DestroyRequest>(&request.payload))
    {
        if (!IsBounded(destroy->retention_decision_id, 256) || !IsSha256Digest(destroy->recovery_evidence_digest))
            return RuntimeProviderError::InvalidRequest;
    }

    if (!IsSha256Digest(context.request_payload_digest) ||
        context.request_payload_digest != ComputeRuntimeRequestPayloadDigest(request.payload))
        return RuntimeProviderError::InvalidRequest;
    return RuntimeProviderError::Ok;
}

std::string CanonicalReceiptMessage(const ProviderReceipt& receipt)
{
    std::string output;
    output.reserve(1024);
    AppendString(output, "sovereign-workspace-runtime-receipt-v1");
    AppendU32(output, receipt.schema_version);
    AppendString(output, receipt.provider_id);
    AppendString(output, receipt.provider_version);
    AppendString(output, receipt.provider_session_id);
    AppendString(output, receipt.provider_session_nonce);
    AppendString(output, receipt.core_host_id);
    AppendString(output, receipt.workspace_id_hex);
    AppendString(output, receipt.workspace_slug);
    AppendString(output, receipt.substrate);
    AppendString(output, receipt.runtime_instance_id);
    AppendU64(output, receipt.instance_generation);
    AppendU32(output, static_cast<std::uint32_t>(receipt.operation));
    AppendU32(output, static_cast<std::uint32_t>(receipt.outcome));
    AppendU32(output, static_cast<std::uint32_t>(receipt.observed_state));
    AppendU32(output, static_cast<std::uint32_t>(receipt.provider_health));
    AppendString(output, receipt.request_id);
    AppendString(output, receipt.idempotency_key);
    AppendString(output, receipt.core_nonce);
    AppendString(output, receipt.authorization_digest);
    AppendString(output, receipt.request_payload_digest);
    AppendU64(output, receipt.provider_sequence);
    AppendU64(output, receipt.observed_at_unix);
    AppendString(output, receipt.image_digest);
    AppendString(output, receipt.profile_digest);
    AppendString(output, receipt.policy_digest);
    AppendString(output, receipt.observed_resource_policy_digest);
    AppendString(output, receipt.observed_isolation_policy_digest);
    AppendOptionalI32(output, receipt.exit_status);
    AppendString(output, receipt.result_digest);
    AppendString(output, receipt.snapshot_manifest_digest);
    AppendString(output, receipt.signature_algorithm);
    AppendString(output, receipt.signing_key_id);
    output.push_back(receipt.test_only ? '\x01' : '\x00');
    return output;
}

RuntimeProviderError Ed25519ProviderReceiptVerifier::Verify(
    const ProviderDescriptor& trusted_descriptor,
    const ProviderSession& session,
    const RuntimeOperationRequest& request,
    const ProviderReceipt& receipt,
    const ProviderTrustStore& trust_store,
    ProviderReceiptReplayGuard& replay_guard,
    std::uint64_t now_unix,
    ReceiptVerificationPolicy policy) const
{
    const auto request_error = ValidateRuntimeRequest(request);
    if (request_error != RuntimeProviderError::Ok)
        return request_error;

    const auto operation = OperationOf(request.payload);
    const auto& context = request.context;
    if (!IsBounded(trusted_descriptor.provider_id, 128) || !IsBounded(trusted_descriptor.provider_version, 64) ||
        trusted_descriptor.protocol_version != 1 || trusted_descriptor.supported_operations.size() > 16 ||
        trusted_descriptor.supported_substrates.size() > 16 ||
        std::any_of(trusted_descriptor.supported_substrates.begin(), trusted_descriptor.supported_substrates.end(),
            [](const std::string& substrate) { return !IsSubstrate(substrate); }) ||
        std::any_of(trusted_descriptor.supported_operations.begin(), trusted_descriptor.supported_operations.end(),
            [](RuntimeOperation candidate) { return candidate < RuntimeOperation::ProbeProvider ||
                candidate > RuntimeOperation::Destroy; }) ||
        !IsBounded(session.provider_id, 128) || !IsBounded(session.provider_version, 64) ||
        !IsBounded(session.core_host_id, 128) || !IsBounded(session.session_id, 128) ||
        !IsBounded(session.session_nonce, 128) || !IsBounded(session.signing_key_id, 128) ||
        session.provider_id != trusted_descriptor.provider_id || session.provider_version != trusted_descriptor.provider_version ||
        session.core_host_id != context.core_host_id || session.session_id.empty() || session.session_nonce.empty() ||
        session.signing_key_id.empty())
        return RuntimeProviderError::UnknownProvider;
    if (!HasOperation(trusted_descriptor, operation))
        return RuntimeProviderError::UnsupportedOperation;
    if (operation != RuntimeOperation::ProbeProvider &&
        std::find(trusted_descriptor.supported_substrates.begin(), trusted_descriptor.supported_substrates.end(), context.substrate) ==
            trusted_descriptor.supported_substrates.end())
        return RuntimeProviderError::UnsupportedOperation;
    if (session.issued_at_unix == 0 || session.expires_at_unix <= session.issued_at_unix ||
        context.issued_at_unix < session.issued_at_unix || context.expires_at_unix > session.expires_at_unix ||
        ExceedsWithSkew(now_unix, session.expires_at_unix, policy.max_clock_skew_seconds))
        return RuntimeProviderError::SessionExpired;
    if (trusted_descriptor.test_only != receipt.test_only)
        return RuntimeProviderError::ContextMismatch;
    if (receipt.test_only && !policy.allow_test_provider)
        return RuntimeProviderError::TestProviderNotAllowed;

    if (receipt.schema_version != 1 || receipt.provider_id != trusted_descriptor.provider_id ||
        !IsValidOutcome(receipt.outcome) || !IsValidInstanceState(receipt.observed_state) ||
        !IsValidProviderHealth(receipt.provider_health) ||
        !IsBounded(receipt.provider_id, 128) || !IsBounded(receipt.provider_version, 64) ||
        !IsBounded(receipt.provider_session_id, 128) || !IsBounded(receipt.provider_session_nonce, 128) ||
        !IsBounded(receipt.core_host_id, 128) || !IsBounded(receipt.request_id, 128) ||
        !IsBounded(receipt.idempotency_key, 128) || !IsBounded(receipt.core_nonce, 128) ||
        !IsBounded(receipt.signing_key_id, 128) ||
        !IsOptionalSha256Digest(receipt.authorization_digest) ||
        !IsOptionalSha256Digest(receipt.request_payload_digest) ||
        !IsOptionalSha256Digest(receipt.image_digest) || !IsOptionalSha256Digest(receipt.profile_digest) ||
        !IsOptionalSha256Digest(receipt.policy_digest) ||
        !IsOptionalSha256Digest(receipt.observed_resource_policy_digest) ||
        !IsOptionalSha256Digest(receipt.observed_isolation_policy_digest) ||
        !IsOptionalSha256Digest(receipt.result_digest) || !IsOptionalSha256Digest(receipt.snapshot_manifest_digest) ||
        receipt.provider_version != trusted_descriptor.provider_version ||
        receipt.provider_session_id != session.session_id || receipt.provider_session_nonce != session.session_nonce ||
        receipt.core_host_id != session.core_host_id || receipt.operation != operation ||
        receipt.request_id != context.request_id || receipt.idempotency_key != context.idempotency_key ||
        receipt.core_nonce != context.core_nonce || receipt.authorization_digest != context.authorization.authorization_digest ||
        receipt.request_payload_digest != context.request_payload_digest ||
        receipt.signing_key_id != session.signing_key_id ||
        receipt.signature_algorithm != "Ed25519")
        return RuntimeProviderError::ContextMismatch;

    if (operation == RuntimeOperation::ProbeProvider)
    {
        if (receipt.observed_state != RuntimeInstanceState::Unknown ||
            !receipt.workspace_id_hex.empty() || !receipt.workspace_slug.empty() || !receipt.substrate.empty() ||
            !receipt.runtime_instance_id.empty() || receipt.instance_generation != 0 ||
            !receipt.image_digest.empty() || !receipt.profile_digest.empty() || !receipt.policy_digest.empty() ||
            !receipt.observed_resource_policy_digest.empty() || !receipt.observed_isolation_policy_digest.empty())
            return RuntimeProviderError::ContextMismatch;
    }
    else
    {
        if (receipt.provider_health != ProviderHealthState::Unknown ||
            receipt.workspace_id_hex != context.workspace_id_hex || receipt.workspace_slug != context.workspace_slug ||
            receipt.substrate != context.substrate || receipt.image_digest != context.image_digest || receipt.profile_digest != context.profile_digest ||
            receipt.policy_digest != context.policy_digest ||
            receipt.observed_resource_policy_digest != context.resource_policy_digest ||
            receipt.observed_isolation_policy_digest != context.isolation_policy_digest)
            return RuntimeProviderError::ContextMismatch;
        if (operation == RuntimeOperation::Provision)
        {
            if (!IsBounded(receipt.runtime_instance_id, 128) || receipt.instance_generation != 1 ||
                receipt.observed_state != RuntimeInstanceState::Created)
                return RuntimeProviderError::ContextMismatch;
        }
        else if (receipt.runtime_instance_id != context.runtime_instance_id)
        {
            return RuntimeProviderError::ContextMismatch;
        }
        else if (operation == RuntimeOperation::Restore)
        {
            const auto& restore = std::get<RestoreRequest>(request.payload);
            if (receipt.instance_generation != restore.target_generation ||
                receipt.snapshot_manifest_digest != restore.data_manifest_digest)
                return RuntimeProviderError::ContextMismatch;
        }
        else if (receipt.instance_generation != context.instance_generation)
        {
            return RuntimeProviderError::ContextMismatch;
        }
    }

    if (receipt.provider_sequence == 0 || receipt.observed_at_unix < context.issued_at_unix ||
        ExceedsWithSkew(receipt.observed_at_unix, context.expires_at_unix, policy.max_clock_skew_seconds) ||
        FutureBeyondSkew(receipt.observed_at_unix, now_unix, policy.max_clock_skew_seconds) ||
        receipt.observed_at_unix < session.issued_at_unix ||
        ExceedsWithSkew(receipt.observed_at_unix, session.expires_at_unix, policy.max_clock_skew_seconds))
        return RuntimeProviderError::TimestampInvalid;
    if (receipt.operation == RuntimeOperation::Execute &&
        (!receipt.exit_status.has_value() || !IsSha256Digest(receipt.result_digest)))
        return RuntimeProviderError::ContextMismatch;
    if (receipt.operation != RuntimeOperation::Execute && receipt.exit_status.has_value())
        return RuntimeProviderError::ContextMismatch;
    if (receipt.operation != RuntimeOperation::Execute && !receipt.result_digest.empty())
        return RuntimeProviderError::ContextMismatch;
    if (receipt.operation != RuntimeOperation::Snapshot && receipt.operation != RuntimeOperation::Restore &&
        !receipt.snapshot_manifest_digest.empty())
        return RuntimeProviderError::ContextMismatch;
    if (receipt.outcome == RuntimeOutcome::Succeeded && !ValidSuccessfulState(receipt))
        return RuntimeProviderError::ContextMismatch;

    if (!trust_store.Durable() && !policy.allow_ephemeral_trust_store)
        return RuntimeProviderError::TrustStoreNotDurable;
    if (!replay_guard.Durable() && !policy.allow_ephemeral_replay_guard)
        return RuntimeProviderError::ReplayGuardNotDurable;

    ProviderPublicKey public_key;
    if (!trust_store.Resolve(trusted_descriptor.provider_id, session.signing_key_id, public_key) ||
        public_key.provider_id != trusted_descriptor.provider_id || public_key.key_id != session.signing_key_id)
        return RuntimeProviderError::UnknownProviderKey;

    EVP_PKEY* raw_key = EVP_PKEY_new_raw_public_key(
        EVP_PKEY_ED25519, nullptr, public_key.ed25519_public_key.data(), public_key.ed25519_public_key.size());
    if (raw_key == nullptr)
        return RuntimeProviderError::SignatureInvalid;
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(raw_key, EVP_PKEY_free);
    EVP_MD_CTX* raw_context = EVP_MD_CTX_new();
    if (raw_context == nullptr)
        return RuntimeProviderError::SignatureInvalid;
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> verify_context(raw_context, EVP_MD_CTX_free);
    if (EVP_DigestVerifyInit(verify_context.get(), nullptr, nullptr, nullptr, key.get()) != 1)
        return RuntimeProviderError::SignatureInvalid;

    const auto message = CanonicalReceiptMessage(receipt);
    if (EVP_DigestVerify(
            verify_context.get(), receipt.signature.data(), receipt.signature.size(),
            reinterpret_cast<const unsigned char*>(message.data()), message.size()) != 1)
        return RuntimeProviderError::SignatureInvalid;

    return replay_guard.Accept(receipt);
}

} // namespace sovereign::workspace_runtime
