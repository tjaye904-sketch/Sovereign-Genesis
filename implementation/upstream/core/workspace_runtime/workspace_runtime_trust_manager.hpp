#pragma once

#include "provider_persistence.hpp"
#include "../audit/audit_log.hpp"
#include "../capability/capability_gate.hpp"
#include "../governance/governance_service.hpp"

#include <string>

namespace sovereign::workspace_runtime
{

// These references are placed in Governance Decision::evidence_ref before an
// Owner approves a provider trust mutation. They bind approval to the exact key.
std::string ProviderKeyTrustEvidenceRef(const ProviderPublicKey& key);
std::string ProviderKeyRotationEvidenceRef(
    const std::string& provider_id,
    const std::string& old_key_id,
    const ProviderPublicKey& replacement);
std::string ProviderKeyRevocationEvidenceRef(
    const std::string& provider_id,
    const std::string& key_id);
std::string ProviderDescriptorPinEvidenceRef(const ProviderDescriptor& descriptor);
std::string ProviderDescriptorRotationEvidenceRef(
    const std::string& provider_id,
    const std::string& expected_current_digest,
    const ProviderDescriptor& replacement);
std::string ProviderDescriptorRevocationEvidenceRef(
    const std::string& provider_id,
    const std::string& expected_current_digest);
std::string ProviderSessionRevocationEvidenceRef(
    const std::string& provider_id,
    const std::string& session_id);
std::string ProviderActivationEvidenceRef(
    const std::string& provider_id,
    const std::string& key_id,
    const std::string& descriptor_digest,
    const std::string& catalog_digest);

class WorkspaceRuntimeTrustManager
{
public:
    WorkspaceRuntimeTrustManager(
        governance::GovernanceService& governance_service,
        capability::CapabilityGate& capability_gate,
        ProviderTrustRegistry& trust_registry,
        audit::AuditLog& audit_log);

    RuntimeProviderError TrustKey(
        const PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const ProviderPublicKey& key,
        std::uint64_t now_unix);

    RuntimeProviderError RotateKey(
        const PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& old_key_id,
        const ProviderPublicKey& replacement,
        std::uint64_t now_unix);

    RuntimeProviderError RevokeKey(
        const PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& key_id,
        std::uint64_t now_unix);
    RuntimeProviderError PinDescriptor(
        const PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const ProviderDescriptor& descriptor,
        std::uint64_t now_unix);
    RuntimeProviderError ReplaceDescriptor(
        const PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& expected_current_digest,
        const ProviderDescriptor& replacement,
        std::uint64_t now_unix);
    RuntimeProviderError RevokeDescriptor(
        const PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& expected_current_digest,
        std::uint64_t now_unix);
    RuntimeProviderError RevokeSession(
        const PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& session_id,
        std::uint64_t now_unix);
    RuntimeProviderError AuthorizeActivation(
        const PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& key_id,
        const std::string& descriptor_digest,
        const std::string& catalog_digest,
        std::uint64_t now_unix);

private:
    RuntimeProviderError Authorize(
        const PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& action,
        const std::string& evidence_ref,
        std::uint64_t now_unix,
        governance::Decision& decision,
        const std::string& required_capability = "workspace.runtime.trust");

    RuntimeProviderError AppendAudit(
        const PrincipalId& actor,
        const char* action,
        const std::string& provider_id,
        const std::string& key_id,
        const std::string& detail);

    governance::GovernanceService& governance_;
    capability::CapabilityGate& capability_gate_;
    ProviderTrustRegistry& trust_registry_;
    audit::AuditLog& audit_log_;
};

} // namespace sovereign::workspace_runtime
