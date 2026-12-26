#include "workspace_runtime_trust_manager.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>

#include <openssl/evp.h>

namespace sovereign::workspace_runtime
{
namespace
{

bool ValidText(const std::string& value, std::size_t maximum)
{
    return !value.empty() && value.size() <= maximum && value.find('\0') == std::string::npos;
}

void AppendU32(std::string& out, std::uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<char>((value >> shift) & 0xffU));
}

void AppendString(std::string& out, const std::string& value)
{
    AppendU32(out, static_cast<std::uint32_t>(value.size()));
    out.append(value);
}

std::string Sha256Hex(const std::string& value)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &size, EVP_sha256(), nullptr) != 1 || size != 32)
        return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string result = "sha256:";
    result.reserve(71);
    for (unsigned int i = 0; i < size; ++i)
    {
        result.push_back(kHex[digest[i] >> 4]);
        result.push_back(kHex[digest[i] & 0x0fU]);
    }
    return result;
}

std::string PublicKeyFingerprint(const ProviderPublicKey& key)
{
    std::string bytes(reinterpret_cast<const char*>(key.ed25519_public_key.data()),
        key.ed25519_public_key.size());
    return Sha256Hex(bytes);
}

bool ValidPublicKey(const ProviderPublicKey& key)
{
    return ValidText(key.provider_id, 128) && ValidText(key.key_id, 128) &&
        std::any_of(key.ed25519_public_key.begin(), key.ed25519_public_key.end(),
            [](std::uint8_t value) { return value != 0; });
}

std::string TrustEvidence(
    const std::string& action,
    const std::string& provider_id,
    const std::string& key_id,
    const std::string& old_key_id,
    const std::string& fingerprint)
{
    if (!ValidText(action, 128) || !ValidText(provider_id, 128) ||
        !ValidText(key_id, 128) || old_key_id.size() > 128 ||
        old_key_id.find('\0') != std::string::npos || !ValidText(fingerprint, 128))
        return {};
    std::string message;
    AppendString(message, "sovereign-provider-trust-change-v1");
    AppendString(message, action);
    AppendString(message, provider_id);
    AppendString(message, key_id);
    AppendString(message, old_key_id);
    AppendString(message, fingerprint);
    return Sha256Hex(message);
}

} // namespace

std::string ProviderKeyTrustEvidenceRef(const ProviderPublicKey& key)
{
    if (!ValidPublicKey(key))
        return {};
    return TrustEvidence("workspace.runtime.provider.trust", key.provider_id,
        key.key_id, {}, PublicKeyFingerprint(key));
}

std::string ProviderKeyRotationEvidenceRef(
    const std::string& provider_id,
    const std::string& old_key_id,
    const ProviderPublicKey& replacement)
{
    if (!ValidPublicKey(replacement) || replacement.provider_id != provider_id ||
        !ValidText(old_key_id, 128) || old_key_id == replacement.key_id)
        return {};
    return TrustEvidence("workspace.runtime.provider.rotate", provider_id,
        replacement.key_id, old_key_id, PublicKeyFingerprint(replacement));
}

std::string ProviderKeyRevocationEvidenceRef(
    const std::string& provider_id,
    const std::string& key_id)
{
    return TrustEvidence("workspace.runtime.provider.revoke", provider_id, key_id, {}, "revoke");
}

std::string ProviderDescriptorPinEvidenceRef(const ProviderDescriptor& descriptor)
{
    const auto digest = ProviderDescriptorDigest(descriptor);
    if (digest.empty())
        return {};
    return TrustEvidence("workspace.runtime.provider.descriptor.pin", descriptor.provider_id,
        descriptor.provider_version, {}, digest);
}

std::string ProviderDescriptorRotationEvidenceRef(
    const std::string& provider_id,
    const std::string& expected_current_digest,
    const ProviderDescriptor& replacement)
{
    const auto digest = ProviderDescriptorDigest(replacement);
    if (digest.empty() || replacement.provider_id != provider_id ||
        !ValidText(expected_current_digest, 71))
        return {};
    return TrustEvidence("workspace.runtime.provider.descriptor.replace", provider_id,
        replacement.provider_version, expected_current_digest, digest);
}

std::string ProviderDescriptorRevocationEvidenceRef(
    const std::string& provider_id,
    const std::string& expected_current_digest)
{
    return TrustEvidence("workspace.runtime.provider.descriptor.revoke", provider_id,
        "descriptor", expected_current_digest, "revoke");
}

std::string ProviderSessionRevocationEvidenceRef(
    const std::string& provider_id,
    const std::string& session_id)
{
    return TrustEvidence("workspace.runtime.provider.session.revoke",
        provider_id, session_id, {}, "session");
}

std::string ProviderActivationEvidenceRef(
    const std::string& provider_id,
    const std::string& key_id,
    const std::string& descriptor_digest,
    const std::string& catalog_digest)
{
    if (!ValidText(provider_id, 128) || !ValidText(key_id, 128) ||
        descriptor_digest.size() != 71 || catalog_digest.size() != 71 ||
        descriptor_digest.rfind("sha256:", 0) != 0 || catalog_digest.rfind("sha256:", 0) != 0)
        return {};
    const auto valid_hex = [](const std::string& digest) {
        return std::all_of(digest.begin() + 7, digest.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        });
    };
    if (!valid_hex(descriptor_digest) || !valid_hex(catalog_digest))
        return {};
    return TrustEvidence("workspace.runtime.provider.activate", provider_id,
        key_id, descriptor_digest, catalog_digest);
}

WorkspaceRuntimeTrustManager::WorkspaceRuntimeTrustManager(
    governance::GovernanceService& governance_service,
    capability::CapabilityGate& capability_gate,
    ProviderTrustRegistry& trust_registry,
    audit::AuditLog& audit_log)
    : governance_(governance_service),
      capability_gate_(capability_gate),
      trust_registry_(trust_registry),
      audit_log_(audit_log)
{
}

RuntimeProviderError WorkspaceRuntimeTrustManager::Authorize(
    const PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& action,
    const std::string& evidence_ref,
    std::uint64_t now_unix,
    governance::Decision& decision,
    const std::string& required_capability)
{
    const auto audit_chain = audit_log_.VerifyChain();
    if (!audit_chain.Ok() || !audit_chain.value)
        return RuntimeProviderError::AuditUnavailable;
    if (::sovereign::IsNil(actor) || now_unix == 0 || evidence_ref.empty())
        return RuntimeProviderError::InvalidRequest;

    const auto capability = capability_gate_.Require(required_capability);
    if (!capability.allowed)
        return RuntimeProviderError::CapabilityDenied;

    const auto rule = governance_.RuleFor(action);
    if (rule.action != action || rule.allow_auto_approval ||
        rule.minimum_approval_authority_role != governance::GovernanceRole::Owner)
        return RuntimeProviderError::GovernanceDenied;

    const auto found = governance_.Get(owner_decision);
    if (!found.Ok())
        return RuntimeProviderError::GovernanceDenied;
    decision = found.value;
    if (decision.action != action || decision.status != governance::DecisionStatus::Approved ||
        decision.requester != actor || ::sovereign::IsNil(decision.requester) ||
        ::sovereign::IsNil(decision.resolved_by) ||
        decision.resolved_by_role != governance::GovernanceRole::Owner ||
        decision.is_auto_approved || decision.evidence_ref != evidence_ref ||
        decision.resolution_reason.empty() || decision.created_unix_seconds == 0 ||
        decision.created_unix_seconds > now_unix ||
        decision.resolved_unix_seconds < decision.created_unix_seconds ||
        decision.resolved_unix_seconds > now_unix ||
        std::all_of(decision.id.bytes.begin(), decision.id.bytes.end(),
            [](std::uint8_t value) { return value == 0; }))
        return RuntimeProviderError::GovernanceDenied;
    return RuntimeProviderError::Ok;
}

RuntimeProviderError WorkspaceRuntimeTrustManager::AppendAudit(
    const PrincipalId& actor,
    const char* action,
    const std::string& provider_id,
    const std::string& key_id,
    const std::string& detail)
{
    audit::AuditEntry entry;
    entry.category = "workspace_runtime_trust";
    entry.action = action;
    entry.actor = actor;
    entry.subject = provider_id + "/" + key_id;
    entry.detail = detail;
    return audit_log_.Append(entry).Ok() ?
        RuntimeProviderError::Ok : RuntimeProviderError::AuditUnavailable;
}

RuntimeProviderError WorkspaceRuntimeTrustManager::AuthorizeActivation(
    const PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& key_id,
    const std::string& descriptor_digest,
    const std::string& catalog_digest,
    std::uint64_t now_unix)
{
    const auto evidence = ProviderActivationEvidenceRef(
        provider_id, key_id, descriptor_digest, catalog_digest);
    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "workspace.runtime.provider.activate", evidence, now_unix, decision,
        "workspace.runtime.activate");
    if (authorized != RuntimeProviderError::Ok)
    {
        if (authorized == RuntimeProviderError::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "activation_denied", provider_id, key_id,
            std::string("result=") + ToString(authorized));
        return logged == RuntimeProviderError::Ok ? authorized : logged;
    }
    return AppendAudit(actor, "activation_authorized", provider_id, key_id,
        "decision=" + ::sovereign::ToHex(decision.id.bytes) +
        ";descriptor=" + descriptor_digest + ";catalog=" + catalog_digest);
}

RuntimeProviderError WorkspaceRuntimeTrustManager::TrustKey(
    const PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const ProviderPublicKey& key,
    std::uint64_t now_unix)
{
    const auto evidence = ProviderKeyTrustEvidenceRef(key);
    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "workspace.runtime.provider.trust", evidence, now_unix, decision);
    if (authorized != RuntimeProviderError::Ok)
    {
        if (authorized == RuntimeProviderError::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "trust_denied", key.provider_id, key.key_id,
            std::string("result=") + ToString(authorized));
        return logged == RuntimeProviderError::Ok ? authorized : logged;
    }
    if (AppendAudit(actor, "trust_requested", key.provider_id, key.key_id,
        "decision=" + ::sovereign::ToHex(decision.id.bytes) + ";fingerprint=" + PublicKeyFingerprint(key)) !=
        RuntimeProviderError::Ok)
        return RuntimeProviderError::AuditUnavailable;
    const auto result = trust_registry_.TrustKey(key) ?
        RuntimeProviderError::Ok : RuntimeProviderError::ProviderRejected;
    const auto logged = AppendAudit(actor, result == RuntimeProviderError::Ok ? "trust_succeeded" : "trust_failed",
        key.provider_id, key.key_id, std::string("result=") + ToString(result));
    return logged == RuntimeProviderError::Ok ? result : logged;
}

RuntimeProviderError WorkspaceRuntimeTrustManager::RotateKey(
    const PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& old_key_id,
    const ProviderPublicKey& replacement,
    std::uint64_t now_unix)
{
    const auto evidence = ProviderKeyRotationEvidenceRef(provider_id, old_key_id, replacement);
    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "workspace.runtime.provider.rotate", evidence, now_unix, decision);
    if (authorized != RuntimeProviderError::Ok)
    {
        if (authorized == RuntimeProviderError::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "rotation_denied", provider_id, replacement.key_id,
            std::string("result=") + ToString(authorized));
        return logged == RuntimeProviderError::Ok ? authorized : logged;
    }
    if (AppendAudit(actor, "rotation_requested", provider_id, replacement.key_id,
        "decision=" + ::sovereign::ToHex(decision.id.bytes) + ";old_key=" + old_key_id +
        ";fingerprint=" + PublicKeyFingerprint(replacement)) != RuntimeProviderError::Ok)
        return RuntimeProviderError::AuditUnavailable;
    const auto result = trust_registry_.RotateKey(provider_id, old_key_id, replacement, now_unix) ?
        RuntimeProviderError::Ok : RuntimeProviderError::ProviderRejected;
    const auto logged = AppendAudit(actor, result == RuntimeProviderError::Ok ? "rotation_succeeded" : "rotation_failed",
        provider_id, replacement.key_id, std::string("result=") + ToString(result));
    return logged == RuntimeProviderError::Ok ? result : logged;
}

RuntimeProviderError WorkspaceRuntimeTrustManager::RevokeKey(
    const PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& key_id,
    std::uint64_t now_unix)
{
    const auto evidence = ProviderKeyRevocationEvidenceRef(provider_id, key_id);
    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "workspace.runtime.provider.revoke", evidence, now_unix, decision);
    if (authorized != RuntimeProviderError::Ok)
    {
        if (authorized == RuntimeProviderError::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "revocation_denied", provider_id, key_id,
            std::string("result=") + ToString(authorized));
        return logged == RuntimeProviderError::Ok ? authorized : logged;
    }
    if (AppendAudit(actor, "revocation_requested", provider_id, key_id,
        "decision=" + ::sovereign::ToHex(decision.id.bytes)) != RuntimeProviderError::Ok)
        return RuntimeProviderError::AuditUnavailable;
    const auto result = trust_registry_.RevokeKey(provider_id, key_id, now_unix) ?
        RuntimeProviderError::Ok : RuntimeProviderError::ProviderRejected;
    const auto logged = AppendAudit(actor, result == RuntimeProviderError::Ok ? "revocation_succeeded" : "revocation_failed",
        provider_id, key_id, std::string("result=") + ToString(result));
    return logged == RuntimeProviderError::Ok ? result : logged;
}

RuntimeProviderError WorkspaceRuntimeTrustManager::PinDescriptor(
    const PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const ProviderDescriptor& descriptor,
    std::uint64_t now_unix)
{
    const auto digest = ProviderDescriptorDigest(descriptor);
    const auto evidence = ProviderDescriptorPinEvidenceRef(descriptor);
    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "workspace.runtime.provider.descriptor.pin", evidence, now_unix, decision);
    if (authorized != RuntimeProviderError::Ok)
    {
        if (authorized == RuntimeProviderError::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "descriptor_pin_denied", descriptor.provider_id,
            "descriptor", std::string("result=") + ToString(authorized));
        return logged == RuntimeProviderError::Ok ? authorized : logged;
    }
    if (AppendAudit(actor, "descriptor_pin_requested", descriptor.provider_id, "descriptor",
        "decision=" + ::sovereign::ToHex(decision.id.bytes) + ";digest=" + digest) !=
        RuntimeProviderError::Ok)
        return RuntimeProviderError::AuditUnavailable;
    const auto result = trust_registry_.PinDescriptor(descriptor, now_unix) ?
        RuntimeProviderError::Ok : RuntimeProviderError::ProviderRejected;
    const auto logged = AppendAudit(actor,
        result == RuntimeProviderError::Ok ? "descriptor_pin_succeeded" : "descriptor_pin_failed",
        descriptor.provider_id, "descriptor", std::string("result=") + ToString(result));
    return logged == RuntimeProviderError::Ok ? result : logged;
}

RuntimeProviderError WorkspaceRuntimeTrustManager::ReplaceDescriptor(
    const PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& expected_current_digest,
    const ProviderDescriptor& replacement,
    std::uint64_t now_unix)
{
    const auto digest = ProviderDescriptorDigest(replacement);
    const auto evidence = ProviderDescriptorRotationEvidenceRef(
        provider_id, expected_current_digest, replacement);
    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "workspace.runtime.provider.descriptor.replace", evidence, now_unix, decision);
    if (authorized != RuntimeProviderError::Ok)
    {
        if (authorized == RuntimeProviderError::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "descriptor_replace_denied", provider_id,
            "descriptor", std::string("result=") + ToString(authorized));
        return logged == RuntimeProviderError::Ok ? authorized : logged;
    }
    if (AppendAudit(actor, "descriptor_replace_requested", provider_id, "descriptor",
        "decision=" + ::sovereign::ToHex(decision.id.bytes) +
        ";old_digest=" + expected_current_digest + ";new_digest=" + digest) !=
        RuntimeProviderError::Ok)
        return RuntimeProviderError::AuditUnavailable;
    const auto result = trust_registry_.ReplaceDescriptor(
        provider_id, expected_current_digest, replacement, now_unix) ?
        RuntimeProviderError::Ok : RuntimeProviderError::ProviderRejected;
    const auto logged = AppendAudit(actor,
        result == RuntimeProviderError::Ok ? "descriptor_replace_succeeded" : "descriptor_replace_failed",
        provider_id, "descriptor", std::string("result=") + ToString(result));
    return logged == RuntimeProviderError::Ok ? result : logged;
}

RuntimeProviderError WorkspaceRuntimeTrustManager::RevokeDescriptor(
    const PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& expected_current_digest,
    std::uint64_t now_unix)
{
    const auto evidence = ProviderDescriptorRevocationEvidenceRef(provider_id, expected_current_digest);
    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "workspace.runtime.provider.descriptor.revoke", evidence, now_unix, decision);
    if (authorized != RuntimeProviderError::Ok)
    {
        if (authorized == RuntimeProviderError::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "descriptor_revoke_denied", provider_id,
            "descriptor", std::string("result=") + ToString(authorized));
        return logged == RuntimeProviderError::Ok ? authorized : logged;
    }
    if (AppendAudit(actor, "descriptor_revoke_requested", provider_id, "descriptor",
        "decision=" + ::sovereign::ToHex(decision.id.bytes) +
        ";digest=" + expected_current_digest) != RuntimeProviderError::Ok)
        return RuntimeProviderError::AuditUnavailable;
    const auto result = trust_registry_.RevokeDescriptor(
        provider_id, expected_current_digest, now_unix) ?
        RuntimeProviderError::Ok : RuntimeProviderError::ProviderRejected;
    const auto logged = AppendAudit(actor,
        result == RuntimeProviderError::Ok ? "descriptor_revoke_succeeded" : "descriptor_revoke_failed",
        provider_id, "descriptor", std::string("result=") + ToString(result));
    return logged == RuntimeProviderError::Ok ? result : logged;
}

RuntimeProviderError WorkspaceRuntimeTrustManager::RevokeSession(
    const PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& session_id,
    std::uint64_t now_unix)
{
    const auto evidence = ProviderSessionRevocationEvidenceRef(provider_id, session_id);
    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "workspace.runtime.provider.session.revoke", evidence, now_unix, decision);
    if (authorized != RuntimeProviderError::Ok)
    {
        if (authorized == RuntimeProviderError::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "session_revoke_denied", provider_id,
            session_id, std::string("result=") + ToString(authorized));
        return logged == RuntimeProviderError::Ok ? authorized : logged;
    }
    if (AppendAudit(actor, "session_revoke_requested", provider_id, session_id,
        "decision=" + ::sovereign::ToHex(decision.id.bytes)) != RuntimeProviderError::Ok)
        return RuntimeProviderError::AuditUnavailable;
    const auto result = trust_registry_.RevokeSession(provider_id, session_id, now_unix) ?
        RuntimeProviderError::Ok : RuntimeProviderError::ProviderRejected;
    const auto logged = AppendAudit(actor,
        result == RuntimeProviderError::Ok ? "session_revoke_succeeded" : "session_revoke_failed",
        provider_id, session_id, std::string("result=") + ToString(result));
    return logged == RuntimeProviderError::Ok ? result : logged;
}

} // namespace sovereign::workspace_runtime
