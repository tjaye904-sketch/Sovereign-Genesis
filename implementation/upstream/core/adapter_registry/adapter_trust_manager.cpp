#include "adapter_registry.hpp"

#include "../common/principal_id.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>

#include <openssl/evp.h>

namespace sovereign::adapter_registry
{
namespace
{

constexpr const char* kTrustCapability = "infrastructure.adapter.trust";

AdapterError Error(AdapterErrorCode code, const char* detail)
{
    return AdapterError{code, adapters::AdapterDispatchState::NotDispatched, false, detail};
}

void AppendField(std::string& output, const std::string& value)
{
    output += std::to_string(value.size());
    output.push_back(':');
    output += value;
}

std::string Sha256Reference(const std::string& value)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &size,
            EVP_sha256(), nullptr) != 1 || size != 32)
        return {};

    static constexpr char digits[] = "0123456789abcdef";
    std::string result = "sha256:";
    result.reserve(71);
    for (unsigned int i = 0; i < size; ++i)
    {
        result.push_back(digits[digest[i] >> 4]);
        result.push_back(digits[digest[i] & 0x0fU]);
    }
    return result;
}

std::string DecisionHex(const governance::DecisionId& decision)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(decision.bytes.size() * 2);
    for (const auto byte : decision.bytes)
    {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 0x0fU]);
    }
    return result;
}

bool IsNilDecision(const governance::DecisionId& decision)
{
    return std::all_of(decision.bytes.begin(), decision.bytes.end(),
        [](std::uint8_t value) { return value == 0; });
}

std::string MakeEvidence(
    const std::string& action,
    const std::string& adapter_id,
    const std::string& previous_digest,
    const std::string& next_digest,
    const std::string& state)
{
    if (action.empty() || adapter_id.empty())
        return {};
    std::string canonical;
    AppendField(canonical, "sovereign.adapter-trust-mutation.v1");
    AppendField(canonical, action);
    AppendField(canonical, adapter_id);
    AppendField(canonical, previous_digest);
    AppendField(canonical, next_digest);
    AppendField(canonical, state);
    return Sha256Reference(canonical);
}

std::string TrustReference(
    const std::string& adapter_id,
    std::uint64_t generation,
    const std::string& descriptor_digest)
{
    return adapters::ComputeAdapterTrustReference(
        adapter_id, generation, descriptor_digest);
}

} // namespace

std::string AdapterTrustPinEvidenceRef(const AdapterDescriptor& descriptor)
{
    const auto digest = adapters::ComputeAdapterDescriptorSha256(descriptor);
    if (digest.empty())
        return {};
    return MakeEvidence("pin", descriptor.adapter_id, {}, digest,
        "generation=1;expires=" + std::to_string(descriptor.expires_at_unix_seconds));
}

std::string AdapterTrustReplacementEvidenceRef(
    const std::string& adapter_id,
    std::uint64_t expected_generation,
    const std::string& expected_current_digest,
    const AdapterDescriptor& replacement)
{
    const auto digest = adapters::ComputeAdapterDescriptorSha256(replacement);
    if (adapter_id.empty() || expected_generation == 0 ||
        replacement.adapter_id != adapter_id ||
        expected_current_digest.size() != 64 || digest.empty() ||
        digest == expected_current_digest)
        return {};
    return MakeEvidence("replace", adapter_id, expected_current_digest, digest,
        std::to_string(expected_generation) + ":" +
            std::to_string(replacement.expires_at_unix_seconds));
}

std::string AdapterTrustStateEvidenceRef(
    const std::string& adapter_id,
    std::uint64_t expected_generation,
    const std::string& expected_current_digest,
    AdapterRevocationState next_state)
{
    if (adapter_id.empty() || expected_generation == 0 ||
        expected_current_digest.size() != 64 ||
        (next_state != AdapterRevocationState::Active &&
         next_state != AdapterRevocationState::Suspended &&
         next_state != AdapterRevocationState::Revoked))
        return {};
    return MakeEvidence("state", adapter_id, expected_current_digest, {},
        std::to_string(expected_generation) + ":" +
            adapters::ToString(next_state));
}

AdapterTrustManager::AdapterTrustManager(
    governance::GovernanceService& governance_service,
    capability::CapabilityGate& capability_gate,
    SqliteAdapterTrustStore& trust_store,
    audit::AuditLog& audit_log)
    : governance_(governance_service),
      capability_gate_(capability_gate),
      trust_store_(trust_store),
      audit_log_(audit_log)
{
}

AdapterError AdapterTrustManager::Authorize(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& action,
    const std::string& evidence_ref,
    std::uint64_t now_unix_seconds,
    governance::Decision& decision)
{
    const auto audit_chain = audit_log_.VerifyChain();
    if (!audit_chain.Ok() || !audit_chain.value)
        return Error(AdapterErrorCode::AuditUnavailable,
            "adapter trust mutation requires an intact Core audit chain");

    if (::sovereign::IsNil(actor) || IsNilDecision(owner_decision) ||
        now_unix_seconds == 0 || evidence_ref.empty())
        return Error(AdapterErrorCode::InvalidRequest,
            "actor, Owner decision, timestamp, and exact evidence reference are required");

    const auto capability = capability_gate_.Require(kTrustCapability);
    if (!capability.allowed)
        return Error(AdapterErrorCode::CapabilityDenied,
            "adapter trust capability is locked, disabled, or unavailable");

    const auto rule = governance_.RuleFor(action);
    if (rule.action != action || rule.allow_auto_approval ||
        rule.minimum_approval_authority_role != governance::GovernanceRole::Owner)
        return Error(AdapterErrorCode::GovernanceDenied,
            "adapter trust action must require explicit Owner approval");

    const auto found = governance_.Get(owner_decision);
    if (!found.Ok())
        return Error(AdapterErrorCode::GovernanceDenied,
            "Owner governance decision could not be resolved");

    decision = found.value;
    if (decision.action != action ||
        decision.status != governance::DecisionStatus::Approved ||
        decision.requester != actor ||
        ::sovereign::IsNil(decision.requester) ||
        ::sovereign::IsNil(decision.resolved_by) ||
        decision.resolved_by_role != governance::GovernanceRole::Owner ||
        decision.is_auto_approved ||
        decision.evidence_ref != evidence_ref ||
        decision.resolution_reason.empty() ||
        decision.created_unix_seconds == 0 ||
        decision.created_unix_seconds > now_unix_seconds ||
        decision.resolved_unix_seconds < decision.created_unix_seconds ||
        decision.resolved_unix_seconds > now_unix_seconds ||
        !::sovereign::IsNil(decision.revoked_by) ||
        decision.revoked_unix_seconds != 0 ||
        IsNilDecision(decision.id))
        return Error(AdapterErrorCode::GovernanceDenied,
            "decision is not a current, exact-evidence, explicit Owner approval for this actor");

    return Error(AdapterErrorCode::Ok, "");
}

AdapterError AdapterTrustManager::AppendAudit(
    const ::sovereign::PrincipalId& actor,
    const char* action,
    const std::string& adapter_id,
    const std::string& detail)
{
    audit::AuditEntry entry;
    entry.category = "adapter_trust";
    entry.action = action;
    entry.actor = actor;
    entry.subject = adapter_id;
    entry.detail = detail;
    return audit_log_.Append(entry).Ok()
        ? Error(AdapterErrorCode::Ok, "")
        : Error(AdapterErrorCode::AuditUnavailable, "adapter trust audit append failed");
}

AdapterError AdapterTrustManager::PinDescriptor(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const AdapterDescriptor& descriptor,
    std::uint64_t now_unix_seconds)
{
    if (const auto valid = adapters::ValidateAdapterDescriptor(descriptor, now_unix_seconds);
        !valid.Ok())
        return valid;
    const auto digest = adapters::ComputeAdapterDescriptorSha256(descriptor);
    const auto evidence = AdapterTrustPinEvidenceRef(descriptor);
    if (digest.empty() || evidence.empty())
        return Error(AdapterErrorCode::DigestFailure, "cannot compute canonical adapter trust evidence");

    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "sovereign.adapter.trust.pin", evidence, now_unix_seconds, decision);
    if (!authorized.Ok())
    {
        if (authorized.code == AdapterErrorCode::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "pin_denied", descriptor.adapter_id,
            std::string("result=") + adapters::ToString(authorized.code));
        return logged.Ok() ? authorized : logged;
    }

    const auto decision_ref = DecisionHex(decision.id);
    const auto requested = AppendAudit(actor, "pin_requested", descriptor.adapter_id,
        "decision=" + decision_ref + ";digest=" + digest);
    if (!requested.Ok())
        return requested;

    AdapterTrustRecord record;
    record.adapter_id = descriptor.adapter_id;
    record.descriptor_sha256 = digest;
    record.trust_reference = TrustReference(descriptor.adapter_id, 1, digest);
    record.minimum_contract_major = descriptor.version.contract_major;
    record.minimum_contract_minor = descriptor.version.contract_minor;
    record.revocation = AdapterRevocationState::Active;
    record.expires_at_unix_seconds = descriptor.expires_at_unix_seconds;
    record.generation = 1;
    record.owner_decision_ref = decision_ref;
    record.enrolled_at_unix_seconds = now_unix_seconds;
    record.updated_at_unix_seconds = now_unix_seconds;

    const bool stored = trust_store_.Enroll(record, now_unix_seconds);
    const auto logged = AppendAudit(actor, stored ? "pin_succeeded" : "pin_failed",
        descriptor.adapter_id, "decision=" + decision_ref +
            ";generation=1;digest=" + digest);
    if (!logged.Ok())
        return logged;
    return stored ? Error(AdapterErrorCode::Ok, "") :
        Error(AdapterErrorCode::Conflict, "adapter already pinned or trust persistence failed");
}

AdapterError AdapterTrustManager::ReplaceDescriptor(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& adapter_id,
    const std::string& expected_current_digest,
    const AdapterDescriptor& replacement,
    std::uint64_t now_unix_seconds)
{
    if (replacement.adapter_id != adapter_id)
        return Error(AdapterErrorCode::InvalidDescriptor,
            "replacement must preserve the pinned adapter identity");
    if (const auto valid = adapters::ValidateAdapterDescriptor(replacement, now_unix_seconds);
        !valid.Ok())
        return valid;

    auto current = trust_store_.Resolve(adapter_id);
    if (!current)
        return current.error();
    if (current->descriptor_sha256 != expected_current_digest)
        return Error(AdapterErrorCode::Stale, "expected descriptor digest does not match the current pin");
    if (current->revocation == AdapterRevocationState::Revoked)
        return Error(AdapterErrorCode::Revoked, "a revoked adapter identity cannot be silently replaced");
    if (now_unix_seconds < current->updated_at_unix_seconds ||
        current->generation >= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return Error(AdapterErrorCode::InvalidRequest,
            "replacement timestamp or trust generation is not monotonic");

    const auto digest = adapters::ComputeAdapterDescriptorSha256(replacement);
    const auto evidence = AdapterTrustReplacementEvidenceRef(
        adapter_id, current->generation, expected_current_digest, replacement);
    if (digest.empty() || evidence.empty())
        return Error(AdapterErrorCode::DigestFailure, "cannot compute replacement trust evidence");

    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision,
        "sovereign.adapter.trust.replace", evidence, now_unix_seconds, decision);
    if (!authorized.Ok())
    {
        if (authorized.code == AdapterErrorCode::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, "replace_denied", adapter_id,
            std::string("result=") + adapters::ToString(authorized.code));
        return logged.Ok() ? authorized : logged;
    }

    const auto decision_ref = DecisionHex(decision.id);
    const auto requested = AppendAudit(actor, "replace_requested", adapter_id,
        "decision=" + decision_ref + ";previous=" + expected_current_digest +
            ";replacement=" + digest);
    if (!requested.Ok())
        return requested;

    AdapterTrustRecord record = *current;
    record.descriptor_sha256 = digest;
    record.trust_reference = TrustReference(adapter_id, current->generation + 1, digest);
    record.minimum_contract_major = replacement.version.contract_major;
    record.minimum_contract_minor = replacement.version.contract_minor;
    record.expires_at_unix_seconds = replacement.expires_at_unix_seconds;
    record.generation = current->generation + 1;
    record.owner_decision_ref = decision_ref;
    record.updated_at_unix_seconds = now_unix_seconds;

    const bool stored = trust_store_.Replace(adapter_id, current->generation,
        expected_current_digest, record, now_unix_seconds);
    const auto logged = AppendAudit(actor, stored ? "replace_succeeded" : "replace_failed",
        adapter_id, "decision=" + decision_ref + ";generation=" +
            std::to_string(record.generation) + ";digest=" + digest);
    if (!logged.Ok())
        return logged;
    return stored ? Error(AdapterErrorCode::Ok, "") :
        Error(AdapterErrorCode::Conflict, "adapter trust changed concurrently or persistence failed");
}

AdapterError AdapterTrustManager::ChangeState(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& adapter_id,
    const std::string& expected_current_digest,
    AdapterRevocationState next_state,
    const std::string& governance_action,
    const char* audit_action,
    std::uint64_t now_unix_seconds)
{
    auto current = trust_store_.Resolve(adapter_id);
    if (!current)
        return current.error();
    if (current->descriptor_sha256 != expected_current_digest)
        return Error(AdapterErrorCode::Stale, "expected descriptor digest does not match the current pin");
    if (now_unix_seconds < current->updated_at_unix_seconds ||
        current->generation >= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return Error(AdapterErrorCode::InvalidRequest,
            "trust state timestamp or generation is not monotonic");

    const bool transition_valid =
        (next_state == AdapterRevocationState::Suspended &&
            current->revocation == AdapterRevocationState::Active) ||
        (next_state == AdapterRevocationState::Active &&
            current->revocation == AdapterRevocationState::Suspended &&
            current->expires_at_unix_seconds > now_unix_seconds) ||
        (next_state == AdapterRevocationState::Revoked &&
            (current->revocation == AdapterRevocationState::Active ||
             current->revocation == AdapterRevocationState::Suspended));
    if (!transition_valid)
        return Error(AdapterErrorCode::Conflict, "requested adapter trust state transition is not permitted");

    const auto evidence = AdapterTrustStateEvidenceRef(
        adapter_id, current->generation, expected_current_digest, next_state);
    if (evidence.empty())
        return Error(AdapterErrorCode::EvidenceInvalid, "cannot compute exact adapter trust state evidence");

    governance::Decision decision;
    const auto authorized = Authorize(actor, owner_decision, governance_action,
        evidence, now_unix_seconds, decision);
    if (!authorized.Ok())
    {
        if (authorized.code == AdapterErrorCode::AuditUnavailable)
            return authorized;
        const auto logged = AppendAudit(actor, (std::string(audit_action) + "_denied").c_str(),
            adapter_id, std::string("result=") + adapters::ToString(authorized.code));
        return logged.Ok() ? authorized : logged;
    }

    const auto decision_ref = DecisionHex(decision.id);
    const auto requested = AppendAudit(actor, (std::string(audit_action) + "_requested").c_str(),
        adapter_id, "decision=" + decision_ref + ";state=" +
            adapters::ToString(next_state) + ";generation=" +
            std::to_string(current->generation));
    if (!requested.Ok())
        return requested;

    const bool stored = trust_store_.SetRevocation(adapter_id, current->generation,
        expected_current_digest, next_state, decision_ref, now_unix_seconds);
    const auto logged = AppendAudit(actor, stored ? (std::string(audit_action) + "_succeeded").c_str()
        : (std::string(audit_action) + "_failed").c_str(), adapter_id,
        "decision=" + decision_ref + ";state=" + adapters::ToString(next_state) +
            ";generation=" + std::to_string(current->generation + 1));
    if (!logged.Ok())
        return logged;
    return stored ? Error(AdapterErrorCode::Ok, "") :
        Error(AdapterErrorCode::Conflict, "adapter trust changed concurrently or persistence failed");
}

AdapterError AdapterTrustManager::Suspend(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& adapter_id,
    const std::string& expected_current_digest,
    std::uint64_t now_unix_seconds)
{
    return ChangeState(actor, owner_decision, adapter_id, expected_current_digest,
        AdapterRevocationState::Suspended, "sovereign.adapter.trust.suspend",
        "suspend", now_unix_seconds);
}

AdapterError AdapterTrustManager::Reinstate(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& adapter_id,
    const std::string& expected_current_digest,
    std::uint64_t now_unix_seconds)
{
    return ChangeState(actor, owner_decision, adapter_id, expected_current_digest,
        AdapterRevocationState::Active, "sovereign.adapter.trust.reinstate",
        "reinstate", now_unix_seconds);
}

AdapterError AdapterTrustManager::Revoke(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& adapter_id,
    const std::string& expected_current_digest,
    std::uint64_t now_unix_seconds)
{
    return ChangeState(actor, owner_decision, adapter_id, expected_current_digest,
        AdapterRevocationState::Revoked, "sovereign.adapter.trust.revoke",
        "revoke", now_unix_seconds);
}

} // namespace sovereign::adapter_registry
