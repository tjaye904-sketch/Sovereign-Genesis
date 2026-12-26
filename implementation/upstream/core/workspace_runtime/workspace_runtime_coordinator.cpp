#include "workspace_runtime_coordinator.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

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

bool Within(const std::string& value, std::size_t maximum)
{
    return value.size() <= maximum && value.find('\0') == std::string::npos;
}

bool Bounded(const std::string& value, std::size_t maximum)
{
    return !value.empty() && Within(value, maximum);
}

bool IsMutating(RuntimeOperation operation)
{
    return operation != RuntimeOperation::ProbeProvider &&
        operation != RuntimeOperation::InspectInstance;
}

std::string GovernanceActionFor(RuntimeOperation operation)
{
    switch (operation)
    {
        case RuntimeOperation::Provision: return "workspace.runtime.provision";
        case RuntimeOperation::Start: return "workspace.runtime.start";
        case RuntimeOperation::Stop: return "workspace.runtime.stop";
        case RuntimeOperation::Restart: return "workspace.runtime.restart";
        case RuntimeOperation::Suspend: return "workspace.runtime.suspend";
        case RuntimeOperation::Execute: return "workspace.runtime.execute";
        case RuntimeOperation::Snapshot: return "workspace.runtime.snapshot";
        case RuntimeOperation::Restore: return "workspace.runtime.restore";
        case RuntimeOperation::Destroy: return "workspace.runtime.destroy";
        case RuntimeOperation::Invalid:
        case RuntimeOperation::ProbeProvider:
        case RuntimeOperation::InspectInstance:
            return {};
    }
    return {};
}

std::string CapabilityFor(RuntimeOperation operation)
{
    switch (operation)
    {
        case RuntimeOperation::ProbeProvider:
        case RuntimeOperation::InspectInstance:
            return "workspace.runtime.inspect";
        case RuntimeOperation::Execute:
            return "workspace.runtime.execute";
        case RuntimeOperation::Provision:
        case RuntimeOperation::Start:
        case RuntimeOperation::Stop:
        case RuntimeOperation::Restart:
        case RuntimeOperation::Suspend:
        case RuntimeOperation::Snapshot:
        case RuntimeOperation::Restore:
        case RuntimeOperation::Destroy:
            return "workspace.runtime.manage";
        case RuntimeOperation::Invalid:
            return {};
    }
    return {};
}

bool SameDescriptor(const ProviderDescriptor& left, const ProviderDescriptor& right)
{
    return left.provider_id == right.provider_id &&
        left.provider_version == right.provider_version &&
        left.protocol_version == right.protocol_version &&
        left.supported_substrates == right.supported_substrates &&
        left.supported_operations == right.supported_operations &&
        left.test_only == right.test_only;
}

std::string Sha256Hex(const std::string& message)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(message.data(), message.size(), digest.data(), &digest_size, EVP_sha256(), nullptr) != 1 ||
        digest_size != 32)
        return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string result = "sha256:";
    result.reserve(71);
    for (unsigned int i = 0; i < digest_size; ++i)
    {
        result.push_back(kHex[digest[i] >> 4]);
        result.push_back(kHex[digest[i] & 0x0fU]);
    }
    return result;
}

std::string AuthorizationDigest(
    const PrincipalId& actor,
    const governance::Decision& decision,
    const capability::GateDecision& gate,
    const ProviderRequestContext& context)
{
    std::string message;
    message.reserve(2048);
    AppendString(message, "sovereign-runtime-authorization-v1");
    AppendString(message, ::sovereign::ToHex(actor.bytes));
    AppendString(message, ::sovereign::ToHex(decision.id.bytes));
    AppendString(message, ::sovereign::ToHex(decision.requester.bytes));
    AppendString(message, ::sovereign::ToHex(decision.resolved_by.bytes));
    AppendString(message, decision.action);
    AppendString(message, decision.summary);
    AppendString(message, decision.evidence_ref);
    AppendU32(message, static_cast<std::uint32_t>(decision.status));
    AppendU32(message, static_cast<std::uint32_t>(decision.resolved_by_role));
    message.push_back(decision.is_auto_approved ? '\x01' : '\x00');
    AppendString(message, decision.resolution_reason);
    AppendU64(message, decision.created_unix_seconds);
    AppendU64(message, decision.resolved_unix_seconds);
    message.push_back(decision.is_override ? '\x01' : '\x00');

    AppendString(message, gate.capability_id);
    AppendString(message, gate.reason);
    AppendU32(message, static_cast<std::uint32_t>(gate.lock_state));
    AppendU32(message, static_cast<std::uint32_t>(gate.consent_state));
    message.push_back(gate.allowed ? '\x01' : '\x00');

    AppendString(message, context.request_id);
    AppendString(message, context.idempotency_key);
    AppendString(message, context.core_nonce);
    AppendString(message, context.core_host_id);
    AppendString(message, context.workspace_id_hex);
    AppendString(message, context.workspace_slug);
    AppendString(message, context.substrate);
    AppendString(message, context.runtime_instance_id);
    AppendU64(message, context.instance_generation);
    AppendString(message, context.image_digest);
    AppendString(message, context.profile_digest);
    AppendString(message, context.policy_digest);
    AppendString(message, context.request_payload_digest);
    AppendString(message, context.resource_policy_digest);
    AppendString(message, context.isolation_policy_digest);
    AppendU64(message, context.issued_at_unix);
    AppendU64(message, context.expires_at_unix);
    AppendString(message, context.authorization.owner_decision_id);
    AppendString(message, context.authorization.capability_decision_id);

    return Sha256Hex(message);
}

} // namespace

std::string RuntimeAuthorizationEvidenceRef(
    const ProviderRequestContext& context,
    const RuntimeRequestPayload& payload)
{
    const auto operation = OperationOf(payload);
    if (operation == RuntimeOperation::Invalid || !IsMutating(operation))
        return {};
    const auto payload_digest = ComputeRuntimeRequestPayloadDigest(payload);
    if (payload_digest.empty() || !Bounded(context.request_id, 128) ||
        !Bounded(context.idempotency_key, 128) || !Bounded(context.core_nonce, 128) ||
        !Bounded(context.core_host_id, 128) || !Bounded(context.workspace_id_hex, 32) ||
        !Bounded(context.workspace_slug, 128) || !Bounded(context.substrate, 32) ||
        !Within(context.runtime_instance_id, 128) || !Within(context.image_digest, 71) ||
        !Within(context.profile_digest, 71) || !Within(context.policy_digest, 71) ||
        !Within(context.resource_policy_digest, 71) || !Within(context.isolation_policy_digest, 71) ||
        context.issued_at_unix == 0 || context.expires_at_unix <= context.issued_at_unix)
        return {};
    std::string message;
    message.reserve(1024);
    AppendString(message, "sovereign-runtime-request-binding-v1");
    AppendU32(message, static_cast<std::uint32_t>(operation));
    AppendString(message, CapabilityFor(operation));
    AppendString(message, payload_digest);
    AppendString(message, context.request_id);
    AppendString(message, context.idempotency_key);
    AppendString(message, context.core_nonce);
    AppendString(message, context.core_host_id);
    AppendString(message, context.workspace_id_hex);
    AppendString(message, context.workspace_slug);
    AppendString(message, context.substrate);
    AppendString(message, context.runtime_instance_id);
    AppendU64(message, context.instance_generation);
    AppendString(message, context.image_digest);
    AppendString(message, context.profile_digest);
    AppendString(message, context.policy_digest);
    AppendString(message, context.resource_policy_digest);
    AppendString(message, context.isolation_policy_digest);
    AppendU64(message, context.issued_at_unix);
    AppendU64(message, context.expires_at_unix);
    const auto digest = Sha256Hex(message);
    return digest.empty() ? std::string{} : "sovereign-runtime-request-v1:" + digest;
}

WorkspaceRuntimeCoordinator::WorkspaceRuntimeCoordinator(
    governance::GovernanceService& governance_service,
    capability::CapabilityGate& capability_gate,
    WorkspaceRuntimeProvider& provider,
    ProviderDescriptor trusted_descriptor,
    ProviderSession session,
    const ProviderTrustRegistry& trust_store,
    ProviderReceiptReplayGuard& replay_guard,
    audit::AuditLog& audit_log,
    ReceiptVerificationPolicy verification_policy)
    : governance_(governance_service),
      capability_gate_(capability_gate),
      provider_(provider),
      trusted_descriptor_(std::move(trusted_descriptor)),
      session_(std::move(session)),
      trust_store_(trust_store),
      replay_guard_(replay_guard),
      audit_log_(audit_log),
      verification_policy_(verification_policy)
{
}

RuntimeDispatchResult WorkspaceRuntimeCoordinator::Dispatch(
    const PrincipalId& actor,
    std::optional<governance::DecisionId> owner_decision,
    ProviderRequestContext context,
    RuntimeRequestPayload payload,
    std::uint64_t now_unix)
{
    RuntimeDispatchResult result;
    const auto operation = OperationOf(payload);
    const auto append_audit = [&](const char* action, RuntimeProviderError code,
                                  const ProviderReceipt* receipt) {
        audit::AuditEntry entry;
        entry.category = "workspace_runtime";
        entry.action = action;
        entry.actor = actor;
        entry.subject = trusted_descriptor_.provider_id + "/" +
            context.workspace_id_hex + "/" + context.request_id;
        entry.detail = std::string("operation=") + ToString(operation) +
            ";result=" + ToString(code) +
            ";owner_decision=" + context.authorization.owner_decision_id +
            ";capability_ref=" + context.authorization.capability_decision_id +
            ";authorization_digest=" + context.authorization.authorization_digest;
        if (receipt != nullptr)
            entry.detail += ";runtime_instance=" + receipt->runtime_instance_id +
                ";provider_sequence=" + std::to_string(receipt->provider_sequence);
        return audit_log_.Append(entry).Ok();
    };
    const auto finish = [&](RuntimeProviderError code) {
        result.error = code;
        const char* action = code == RuntimeProviderError::Ok ?
            "dispatch_succeeded" : "dispatch_denied_or_failed";
        if (!append_audit(action, code, code == RuntimeProviderError::Ok ? &result.receipt : nullptr))
            result.error = RuntimeProviderError::AuditUnavailable;
        return result;
    };

    const auto audit_chain = audit_log_.VerifyChain();
    if (!audit_chain.Ok() || !audit_chain.value)
    {
        result.error = RuntimeProviderError::AuditUnavailable;
        return result;
    }
    if (operation == RuntimeOperation::Invalid || now_unix == 0 || ::sovereign::IsNil(actor))
    {
        return finish(RuntimeProviderError::InvalidRequest);
    }

    ProviderDescriptor current_pinned_descriptor;
    std::string current_pinned_digest;
    if (!trust_store_.ResolveDescriptor(trusted_descriptor_.provider_id,
            current_pinned_descriptor, current_pinned_digest) ||
        !SameDescriptor(current_pinned_descriptor, trusted_descriptor_) ||
        current_pinned_digest != ProviderDescriptorDigest(trusted_descriptor_))
    {
        return finish(RuntimeProviderError::ProviderDescriptorMismatch);
    }

    if (!Bounded(trusted_descriptor_.provider_id, 128) ||
        !Bounded(trusted_descriptor_.provider_version, 64) ||
        trusted_descriptor_.protocol_version != 1 ||
        trusted_descriptor_.supported_operations.size() > 16 ||
        trusted_descriptor_.supported_substrates.size() > 16 ||
        !SameDescriptor(provider_.InspectProvider(), trusted_descriptor_))
    {
        return finish(RuntimeProviderError::ProviderDescriptorMismatch);
    }
    if (trusted_descriptor_.test_only && !verification_policy_.allow_test_provider)
    {
        return finish(RuntimeProviderError::TestProviderNotAllowed);
    }
    if (std::find(trusted_descriptor_.supported_operations.begin(),
            trusted_descriptor_.supported_operations.end(), operation) ==
        trusted_descriptor_.supported_operations.end())
    {
        return finish(RuntimeProviderError::UnsupportedOperation);
    }
    if (operation != RuntimeOperation::ProbeProvider &&
        std::find(trusted_descriptor_.supported_substrates.begin(),
            trusted_descriptor_.supported_substrates.end(), context.substrate) ==
        trusted_descriptor_.supported_substrates.end())
    {
        return finish(RuntimeProviderError::UnsupportedOperation);
    }
    if (!Bounded(session_.provider_id, 128) || !Bounded(session_.provider_version, 64) ||
        !Bounded(session_.core_host_id, 128) || !Bounded(session_.session_id, 128) ||
        !Bounded(session_.session_nonce, 128) || !Bounded(session_.signing_key_id, 128) ||
        session_.provider_id != trusted_descriptor_.provider_id ||
        session_.provider_version != trusted_descriptor_.provider_version ||
        session_.core_host_id != context.core_host_id || session_.issued_at_unix == 0 ||
        session_.expires_at_unix <= session_.issued_at_unix ||
        context.issued_at_unix < session_.issued_at_unix ||
        session_.expires_at_unix <= now_unix || session_.issued_at_unix > now_unix)
    {
        return finish(RuntimeProviderError::SessionExpired);
    }
    ProviderSessionRecord active_session;
    if (!trust_store_.ResolveSession(session_.session_id, active_session))
        return finish(RuntimeProviderError::SessionNotFound);
    if (active_session.revoked_at_unix != 0)
        return finish(RuntimeProviderError::SessionRevoked);
    if (active_session.expires_at_unix <= now_unix)
        return finish(RuntimeProviderError::SessionExpired);
    if (active_session.provider_id != session_.provider_id ||
        active_session.provider_version != session_.provider_version ||
        active_session.core_host_id != session_.core_host_id ||
        active_session.session_id != session_.session_id ||
        active_session.signing_key_id != session_.signing_key_id ||
        active_session.session_nonce_digest != ProviderSessionNonceDigest(session_) ||
        active_session.issued_at_unix != session_.issued_at_unix ||
        active_session.expires_at_unix != session_.expires_at_unix)
        return finish(RuntimeProviderError::SessionMismatch);

    if (!trust_store_.Durable() && !verification_policy_.allow_ephemeral_trust_store)
    {
        return finish(RuntimeProviderError::TrustStoreNotDurable);
    }
    ProviderPublicKey active_session_key;
    if (!trust_store_.Resolve(session_.provider_id, session_.signing_key_id, active_session_key))
        return finish(RuntimeProviderError::UnknownProviderKey);
    if (!replay_guard_.Durable() && !verification_policy_.allow_ephemeral_replay_guard)
    {
        return finish(RuntimeProviderError::ReplayGuardNotDurable);
    }

    if (context.request_id.empty() || context.request_id.size() > 128 ||
        context.idempotency_key.empty() || context.idempotency_key.size() > 128 ||
        context.core_nonce.empty() || context.core_nonce.size() > 128 ||
        context.core_host_id.empty() || context.core_host_id.size() > 128 ||
        context.workspace_id_hex.size() > 32 || context.workspace_slug.size() > 128 ||
        context.substrate.size() > 32 || context.runtime_instance_id.size() > 128 ||
        context.image_digest.size() > 71 || context.profile_digest.size() > 71 ||
        context.policy_digest.size() > 71 || context.resource_policy_digest.size() > 71 ||
        context.isolation_policy_digest.size() > 71 ||
        context.issued_at_unix == 0 || context.issued_at_unix > now_unix ||
        context.expires_at_unix <= now_unix || context.expires_at_unix <= context.issued_at_unix ||
        context.expires_at_unix > session_.expires_at_unix)
    {
        return finish(RuntimeProviderError::InvalidRequest);
    }

    context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(payload);
    context.authorization = {};
    const auto expected_evidence_ref = IsMutating(operation) ?
        RuntimeAuthorizationEvidenceRef(context, payload) : std::string{};
    if (IsMutating(operation) && expected_evidence_ref.empty())
    {
        return finish(RuntimeProviderError::InvalidRequest);
    }

    if (IsMutating(operation))
    {
        const auto action = GovernanceActionFor(operation);
        if (!owner_decision.has_value() || action.empty())
        {
            return finish(RuntimeProviderError::GovernanceDenied);
        }

        const auto rule = governance_.RuleFor(action);
        if (rule.action != action || rule.allow_auto_approval ||
            rule.minimum_approval_authority_role != governance::GovernanceRole::Owner)
        {
            return finish(RuntimeProviderError::GovernanceDenied);
        }

        const auto decision_result = governance_.Get(*owner_decision);
        if (!decision_result.Ok())
        {
            return finish(RuntimeProviderError::GovernanceDenied);
        }
        const auto& decision = decision_result.value;
        if (decision.action != action || decision.status != governance::DecisionStatus::Approved ||
            decision.resolved_by_role != governance::GovernanceRole::Owner || decision.is_auto_approved ||
            ::sovereign::IsNil(decision.requester) || decision.requester != actor ||
            ::sovereign::IsNil(decision.resolved_by) ||
            std::all_of(decision.id.bytes.begin(), decision.id.bytes.end(), [](std::uint8_t byte) { return byte == 0; }) ||
            decision.created_unix_seconds == 0 || decision.created_unix_seconds > now_unix ||
            decision.resolved_unix_seconds < decision.created_unix_seconds ||
            decision.resolved_unix_seconds > now_unix || decision.summary.size() > 4096 ||
            decision.evidence_ref.size() > 256 || decision.resolution_reason.empty() ||
            decision.resolution_reason.size() > 4096 ||
            decision.evidence_ref != expected_evidence_ref)
        {
            return finish(RuntimeProviderError::GovernanceDenied);
        }

        const auto capability_id = CapabilityFor(operation);
        const auto gate = capability_gate_.Require(capability_id);
        if (!gate.allowed)
        {
            return finish(RuntimeProviderError::CapabilityDenied);
        }

        context.authorization.owner_decision_id = ::sovereign::ToHex(decision.id.bytes);
        context.authorization.capability_decision_id =
            "capability-gate:" + gate.capability_id + ":" + context.request_id;
        context.authorization.authorization_digest = AuthorizationDigest(actor, decision, gate, context);
        if (context.authorization.authorization_digest.empty())
        {
            return finish(RuntimeProviderError::Unavailable);
        }
    }
    else
    {
        if (owner_decision.has_value())
        {
            return finish(RuntimeProviderError::InvalidRequest);
        }
        const auto gate = capability_gate_.Require(CapabilityFor(operation));
        if (!gate.allowed)
        {
            return finish(RuntimeProviderError::CapabilityDenied);
        }
    }

    RuntimeOperationRequest request{context, std::move(payload)};
    const auto request_error = ValidateRuntimeRequest(request);
    if (request_error != RuntimeProviderError::Ok)
        return finish(request_error);

    if (!append_audit("dispatch_requested", RuntimeProviderError::Ok, nullptr))
        return finish(RuntimeProviderError::AuditUnavailable);

    const auto call = provider_.Submit(session_, request);
    if (!call.Ok())
        return finish(call.error);

    result.error = verifier_.Verify(
        trusted_descriptor_, session_, request, call.receipt,
        trust_store_, replay_guard_, now_unix, verification_policy_);
    if (result.error == RuntimeProviderError::Ok)
    {
        result.receipt = call.receipt;
        if (operation == RuntimeOperation::Execute)
        {
            if (!call.receipt.exit_status.has_value() || call.result_output.size() > 2048 ||
                ComputeRuntimeExecutionResultDigest(*call.receipt.exit_status, call.result_output) !=
                    call.receipt.result_digest)
                return finish(RuntimeProviderError::ContextMismatch);
            result.result_output = call.result_output;
        }
    }
    return finish(result.error);
}

} // namespace sovereign::workspace_runtime
