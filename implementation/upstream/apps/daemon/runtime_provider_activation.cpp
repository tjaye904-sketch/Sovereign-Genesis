#include "runtime_provider_activation.hpp"

#include "../../core/workspace_runtime/hybrid_runtime_supervisor.hpp"
#include "../../core/workspace_runtime/provider_bootstrap_gate.hpp"
#include "../../core/workspace_runtime/provider_signing_key_store.hpp"
#include "../../core/workspace_runtime/workspace_runtime_trust_manager.hpp"
#include "../../core/audit/audit_types.hpp"

#include <array>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <string>

#include <unistd.h>

namespace sovereign::daemon
{
namespace
{
constexpr const char* kProviderId = "sovereign.hybrid.workspace-runtime";

std::string JsonError(const std::string& code)
{
    return "{\"ok\":false,\"error\":\"" + code + "\"}";
}

std::uint64_t NowUnix()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

std::string HexBytes(const std::uint8_t* bytes, std::size_t size)
{
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < size; ++i)
        output << std::setw(2) << static_cast<unsigned>(bytes[i]);
    return output.str();
}

void AuditFailure(product::SovereignHost& host, const sovereign::PrincipalId& actor,
    const std::string& reason)
{
    audit::AuditEntry entry;
    entry.category = "workspace_runtime_provider";
    entry.action = "control_request_failed";
    entry.actor = actor;
    entry.subject = kProviderId;
    entry.detail = reason;
    static_cast<void>(host.Audit().Append(entry));
}

bool IsOwnerSession(product::SovereignHost& host, const sovereign::SessionId& session_id,
    sovereign::PrincipalId& actor)
{
    const auto session = host.Identity().ValidateSession(session_id);
    if (!session.Ok())
        return false;
    const auto principal = host.Identity().GetPrincipal(session.value.principal_id);
    if (!principal.Ok() ||
        principal.value.kind != sovereign::identity::PrincipalKind::Owner ||
        principal.value.status != sovereign::identity::PrincipalStatus::Active)
        return false;
    actor = principal.value.id;
    return true;
}

std::string DecisionResponse(const std::string& status,
    const sovereign::governance::DecisionId& decision)
{
    return "{\"ok\":true,\"status\":\"" + status +
        "\",\"decision_id\":\"" + sovereign::ToHex(decision.bytes) + "\"}";
}
} // namespace

std::string HandleRuntimeProviderControlRequest(
    const std::string& request,
    uid_t peer_uid,
    gid_t peer_gid,
    product::SovereignHost& host,
    const RuntimeProviderActivationResources& resources)
{
    if (peer_uid != ::geteuid() || peer_gid != ::getegid())
        return JsonError("peer_credentials_rejected");

    std::istringstream input(request);
    std::string operation;
    std::string session_hex;
    std::string decision_hex;
    std::string extra;
    if (!(input >> operation >> session_hex) || session_hex.size() != 32)
        return JsonError("invalid_control_request");

    const bool requires_decision =
        operation == "activate" || operation == "trust-apply" || operation == "pin-apply";
    const bool supported_operation = requires_decision ||
        operation == "inspect" || operation == "trust-request" || operation == "pin-request";
    if (!supported_operation)
        return JsonError("unsupported_control_operation");
    if (requires_decision)
    {
        if (!(input >> decision_hex) || decision_hex.size() != 32 || (input >> extra))
            return JsonError("invalid_decision_request");
    }
    else if (input >> extra)
    {
        return JsonError("unexpected_control_request_fields");
    }

    sovereign::SessionId session_id{};
    if (!sovereign::FromHex(session_hex, session_id.bytes))
        return JsonError("invalid_session_id");
    sovereign::PrincipalId actor{};
    if (!IsOwnerSession(host, session_id, actor))
        return JsonError("active_owner_session_required");

    sovereign::governance::DecisionId decision_id{};
    if (requires_decision &&
        !sovereign::FromHex(decision_hex, decision_id.bytes))
        return JsonError("invalid_decision_id");

    if (!resources.trust_store || !resources.trust_store->Ready() ||
        !resources.trust_store->Durable() || !resources.replay_guard ||
        !resources.replay_guard->Ready() || !resources.replay_guard->Durable())
    {
        AuditFailure(host, actor, "control_denied:durable_provider_state_unavailable");
        return JsonError("durable_provider_state_unavailable");
    }

    std::string key_error;
    auto key_material = workspace_runtime::SystemdCredentialProviderKeyStore::LoadFromEnvironment(key_error);
    if (!key_material)
    {
        AuditFailure(host, actor, "control_denied:protected_provider_credential_unavailable");
        return JsonError("protected_provider_credential_unavailable");
    }

    auto activation_config = resources.backend_config;
    std::string catalog_error;
    if (!ReloadRuntimeProviderCatalog(resources.catalog_path, activation_config, catalog_error))
    {
        AuditFailure(host, actor, "control_denied:workspace_catalog_reload_failed");
        return JsonError("workspace_catalog_reload_failed");
    }
    auto supervisor = workspace_runtime::HybridRuntimeSupervisor(activation_config);
    const auto catalog_digest = supervisor.CatalogDigest();
    const auto descriptor = workspace_runtime::HybridRuntimeProviderDescriptor();
    const auto descriptor_digest = workspace_runtime::ProviderDescriptorDigest(descriptor);
    if (descriptor_digest.empty() || key_material->public_key.provider_id != kProviderId ||
        key_material->identity.key_id.empty() ||
        key_material->identity.key_id != key_material->public_key.key_id)
        return JsonError("provider_identity_invalid");

    if (operation == "inspect")
    {
        return "{\"ok\":true,\"provider_id\":\"" + std::string(kProviderId) +
            "\",\"provider_version\":\"" + descriptor.provider_version +
            "\",\"key_id\":\"" + key_material->identity.key_id +
            "\",\"public_key\":\"" + HexBytes(key_material->public_key.ed25519_public_key.data(),
                key_material->public_key.ed25519_public_key.size()) +
            "\",\"descriptor_digest\":\"" + descriptor_digest +
            "\",\"catalog_digest\":\"" + catalog_digest +
            "\",\"workspace_count\":" + std::to_string(activation_config.workspaces.size()) + "}";
    }

    if (operation == "trust-request")
    {
        const auto request_result = host.Governance().RequestDecision(
            actor, sovereign::governance::GovernanceRole::Owner,
            "workspace.runtime.provider.trust",
            "Owner request to trust the local hybrid workspace runtime signing key",
            workspace_runtime::ProviderKeyTrustEvidenceRef(key_material->public_key));
        if (!request_result.Ok())
            return JsonError("provider_key_trust_request_failed");
        return DecisionResponse("pending_owner_approval", request_result.value);
    }

    if (operation == "trust-apply")
    {
        const auto result = host.TrustWorkspaceRuntimeProviderKey(
            actor, decision_id, key_material->public_key, NowUnix());
        if (result != workspace_runtime::RuntimeProviderError::Ok)
        {
            AuditFailure(host, actor, "provider_key_trust_apply_denied");
            return JsonError("provider_key_trust_apply_denied");
        }
        return DecisionResponse("trusted", decision_id);
    }

    if (operation == "pin-request")
    {
        const auto request_result = host.Governance().RequestDecision(
            actor, sovereign::governance::GovernanceRole::Owner,
            "workspace.runtime.provider.descriptor.pin",
            "Owner request to pin the local hybrid workspace runtime descriptor",
            workspace_runtime::ProviderDescriptorPinEvidenceRef(descriptor));
        if (!request_result.Ok())
            return JsonError("provider_descriptor_pin_request_failed");
        return DecisionResponse("pending_owner_approval", request_result.value);
    }

    if (operation == "pin-apply")
    {
        const auto result = host.PinWorkspaceRuntimeProviderDescriptor(
            actor, decision_id, descriptor, NowUnix());
        if (result != workspace_runtime::RuntimeProviderError::Ok)
        {
            AuditFailure(host, actor, "provider_descriptor_pin_apply_denied");
            return JsonError("provider_descriptor_pin_apply_denied");
        }
        return DecisionResponse("pinned", decision_id);
    }

    const auto decision = host.Governance().Get(decision_id);
    if (!decision.Ok() ||
        decision.value.action != "workspace.runtime.provider.activate" ||
        decision.value.status != sovereign::governance::DecisionStatus::Approved ||
        decision.value.resolved_by != actor ||
        decision.value.resolved_by_role != sovereign::governance::GovernanceRole::Owner ||
        decision.value.is_auto_approved)
    {
        AuditFailure(host, actor, "activation_denied:exact_owner_approval_required");
        return JsonError("exact_owner_approval_required");
    }
    if (host.WorkspaceRuntimeActive())
        return JsonError("workspace_runtime_already_active");

    workspace_runtime::ProviderDescriptor pinned_descriptor;
    std::string pinned_digest;
    if (!resources.trust_store->ResolveDescriptor(kProviderId, pinned_descriptor, pinned_digest) ||
        pinned_digest != workspace_runtime::ProviderDescriptorDigest(pinned_descriptor))
    {
        AuditFailure(host, actor, "activation_denied:pinned_provider_descriptor_unavailable");
        return JsonError("pinned_provider_descriptor_unavailable");
    }
    const auto evidence = workspace_runtime::ProviderActivationEvidenceRef(
        kProviderId, key_material->identity.key_id, pinned_digest, catalog_digest);
    if (evidence.empty() || decision.value.evidence_ref != evidence)
    {
        AuditFailure(host, actor, "activation_denied:approved_evidence_mismatch");
        return JsonError("approved_evidence_mismatch");
    }

    const auto bootstrap = workspace_runtime::HybridRuntimeProviderBootstrapGate::Evaluate(
        *key_material, descriptor, *resources.trust_store, *resources.replay_guard, activation_config);
    if (!bootstrap.Ready())
    {
        AuditFailure(host, actor, "activation_denied:provider_bootstrap_not_ready:" + bootstrap.detail);
        return JsonError("provider_bootstrap_not_ready");
    }

    const auto now = NowUnix();
    const auto authorized = host.AuthorizeWorkspaceRuntimeProviderActivation(
        actor, decision_id, kProviderId, key_material->identity.key_id,
        pinned_digest, catalog_digest, now);
    if (authorized != workspace_runtime::RuntimeProviderError::Ok)
    {
        AuditFailure(host, actor, "activation_denied:core_authorization_failed");
        return JsonError("core_authorization_failed");
    }

    try
    {
        auto provider = std::make_shared<workspace_runtime::HybridWorkspaceRuntimeProvider>(
            workspace_runtime::HybridRuntimeSupervisor(activation_config),
            std::move(key_material->identity));
        if (!host.ConfigureWorkspaceRuntime(provider, resources.replay_guard, now, 300))
        {
            const auto aborted = host.AbortWorkspaceRuntimeProviderActivation(
                session_id, "provider_session_or_audit_handshake_failed");
            if (aborted != workspace_runtime::RuntimeProviderError::Ok)
                AuditFailure(host, actor, "activation_failed:rollback_audit_unavailable");
            return JsonError("provider_activation_failed");
        }
    }
    catch (...)
    {
        const auto aborted = host.AbortWorkspaceRuntimeProviderActivation(
            session_id, "provider_construction_or_activation_exception");
        if (aborted != workspace_runtime::RuntimeProviderError::Ok)
            AuditFailure(host, actor, "activation_failed:rollback_audit_unavailable");
        return JsonError("provider_activation_failed");
    }

    return "{\"ok\":true,\"status\":\"activated\",\"provider_id\":\"" +
        std::string(kProviderId) + "\",\"session_active\":true}";
}

} // namespace sovereign::daemon
