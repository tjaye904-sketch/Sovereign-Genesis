#include "sovereign/governance.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace sovereign::governance {
namespace {

constexpr std::size_t kMaximumPolicyRules = 1024U;
constexpr std::size_t kMaximumPolicyValues = 1024U;
constexpr std::size_t kMaximumLedgerEntries = 10'000U;

bool nonempty(const std::string& value, std::size_t maximum = 256U) {
    return !value.empty() && value.size() <= maximum;
}

bool valid_scope(const Scope& scope) {
    if (scope.size() > 64U) return false;
    for (const auto& [key, value] : scope) {
        if (!nonempty(key, 128U) || !nonempty(value, 512U)) return false;
    }
    return true;
}

bool scope_is_subset(const Scope& requested, const Scope& granted) {
    for (const auto& [key, value] : requested) {
        const auto found = granted.find(key);
        if (found == granted.end() || found->second != value) return false;
    }
    return true;
}

bool valid_request(const AuthorizationRequest& request) {
    if (!nonempty(request.id.value) || !nonempty(request.principal.value) ||
        !nonempty(request.session.value) || !nonempty(request.action.value) ||
        !nonempty(request.resource.type, 128U) || !nonempty(request.resource.id) ||
        !nonempty(request.purpose.value, 128U) || !nonempty(request.environment, 128U) ||
        !nonempty(request.target_binding, 1024U) || !nonempty(request.expected_policy_version.value, 128U))
        return false;
    return valid_scope(request.scope);
}

bool valid_session(const AuthenticatedSession& session) {
    const auto strength = static_cast<unsigned int>(session.strength());
    return nonempty(session.principal().value) && nonempty(session.id().value) &&
        nonempty(session.channel(), 128U) && session.issued_at() >= 0 &&
        session.expires_at() > session.issued_at() &&
        strength >= static_cast<unsigned int>(AuthenticationStrength::Password) &&
        strength <= static_cast<unsigned int>(AuthenticationStrength::RiskStepUp);
}

} // namespace

AuthorizationService::AuthorizationService(PolicySnapshot policy) : policy_(std::move(policy)) {
    validate_policy(policy_);
}

void AuthorizationService::validate_policy(const PolicySnapshot& policy) {
    if (!nonempty(policy.version.value, 128U)) throw std::invalid_argument("policy version is required");
    if (policy.rules.empty() || policy.rules.size() > kMaximumPolicyRules)
        throw std::invalid_argument("policy rule count is outside configured bounds");
    for (std::size_t i = 0; i < policy.rules.size(); ++i) {
        const auto& rule = policy.rules[i];
        if (!nonempty(rule.action.value) || !nonempty(rule.resource_type, 128U) ||
            !nonempty(rule.purpose.value, 128U) || rule.maximum_receipt_lifetime_ms <= 0 ||
            rule.maximum_receipt_lifetime_ms > 300'000 ||
            static_cast<unsigned int>(rule.minimum_strength) < static_cast<unsigned int>(AuthenticationStrength::Password) ||
            static_cast<unsigned int>(rule.minimum_strength) > static_cast<unsigned int>(AuthenticationStrength::RiskStepUp) ||
            rule.allowed_resource_ids.empty() || rule.allowed_resource_ids.size() > kMaximumPolicyValues ||
            rule.allowed_scope_values.size() > 64U ||
            (rule.requires_owner_approval && !nonempty(rule.required_approver.value)))
            throw std::invalid_argument("policy rule is incomplete or invalid");
        for (const auto& resource_id : rule.allowed_resource_ids) {
            if (!nonempty(resource_id)) throw std::invalid_argument("policy resource id is invalid");
        }
        for (const auto& [key, values] : rule.allowed_scope_values) {
            if (!nonempty(key, 128U) || values.empty() || values.size() > kMaximumPolicyValues)
                throw std::invalid_argument("policy scope constraint is invalid");
            for (const auto& value : values) {
                if (!nonempty(value, 512U)) throw std::invalid_argument("policy scope value is invalid");
            }
        }
        for (std::size_t j = i + 1; j < policy.rules.size(); ++j) {
            const auto& other = policy.rules[j];
            if (rule.action == other.action && rule.resource_type == other.resource_type &&
                rule.purpose == other.purpose)
                throw std::invalid_argument("duplicate policy rule");
        }
    }
}

const PolicyRule* AuthorizationService::find_rule_locked(const AuthorizationRequest& request) const {
    const auto found = std::find_if(policy_.rules.begin(), policy_.rules.end(), [&](const PolicyRule& rule) {
        return rule.action == request.action && rule.resource_type == request.resource.type &&
            rule.purpose == request.purpose;
    });
    return found == policy_.rules.end() ? nullptr : &*found;
}

PolicyDecision AuthorizationService::evaluate_locked(
    const AuthorizationRequest& request,
    const AuthenticatedSession& session,
    const std::optional<ConsentGrant>& consent,
    const std::optional<OwnerApproval>& approval,
    Timestamp now) const {
    PolicyDecision result;
    result.policy_version = policy_.version;
    if (revocation_unavailable_) {
        result.reason = DenialReason::Unavailable;
        return result;
    }
    if (!valid_request(request) || now < 0 || !valid_session(session)) {
        result.reason = DenialReason::InvalidRequest;
        return result;
    }
    if (request.expected_policy_version != policy_.version) {
        result.reason = DenialReason::StalePolicy;
        return result;
    }
    if (request.principal != session.principal() || request.session != session.id()) {
        result.reason = DenialReason::InvalidSession;
        return result;
    }
    if (now < session.issued_at() || now >= session.expires_at()) {
        result.reason = DenialReason::ExpiredSession;
        return result;
    }
    if (revoked_sessions_.contains(session.id().value)) {
        result.reason = DenialReason::RevokedSession;
        return result;
    }
    const auto* rule = find_rule_locked(request);
    if (!rule) {
        result.reason = DenialReason::UnknownAction;
        return result;
    }
    result.requires_consent = rule->requires_consent;
    result.requires_owner_approval = rule->requires_owner_approval;
    if (static_cast<unsigned int>(session.strength()) < static_cast<unsigned int>(rule->minimum_strength)) {
        result.reason = DenialReason::InsufficientAuthentication;
        return result;
    }
    if (!rule->allowed_resource_ids.contains(request.resource.id)) {
        result.reason = DenialReason::InvalidRequest;
        return result;
    }
    for (const auto& [key, value] : request.scope) {
        const auto constraint = rule->allowed_scope_values.find(key);
        if (constraint == rule->allowed_scope_values.end() || !constraint->second.contains(value)) {
            result.reason = DenialReason::InvalidRequest;
            return result;
        }
    }
    if (rule->requires_consent) {
        if (!consent) {
            result.reason = DenialReason::ConsentRequired;
            return result;
        }
        if (!nonempty(consent->id_.value) || !valid_scope(consent->scope_) || consent->principal_ != request.principal ||
            consent->session_ != request.session || consent->resource_ != request.resource ||
            consent->purpose_ != request.purpose || !scope_is_subset(request.scope, consent->scope_)) {
            result.reason = DenialReason::InvalidConsent;
            return result;
        }
        if (now < consent->issued_at_ || now >= consent->expires_at_) {
            result.reason = DenialReason::ExpiredConsent;
            return result;
        }
        if (revoked_consents_.contains(consent->id_.value)) {
            result.reason = DenialReason::RevokedConsent;
            return result;
        }
    }
    if (rule->requires_owner_approval) {
        if (!approval) {
            result.reason = DenialReason::ApprovalRequired;
            return result;
        }
        if (!nonempty(approval->id_.value) || approval->approver_ != rule->required_approver ||
            !nonempty(approval->session_.value) || approval->request_ != request ||
            !nonempty(approval->nonce_, 256U)) {
            result.reason = DenialReason::InvalidApproval;
            return result;
        }
        if (now < approval->issued_at_ || now >= approval->expires_at_) {
            result.reason = DenialReason::ExpiredApproval;
            return result;
        }
        if (revoked_approvals_.contains(approval->id_.value)) {
            result.reason = DenialReason::RevokedApproval;
            return result;
        }
        if (consumed_approvals_.contains(approval->id_.value)) {
            result.reason = DenialReason::ApprovalReplayed;
            return result;
        }
    }
    result.allowed = true;
    result.reason = DenialReason::None;
    return result;
}

PolicyDecision AuthorizationService::evaluate(
    const AuthorizationRequest& request,
    const AuthenticatedSession& session,
    const std::optional<ConsentGrant>& consent,
    const std::optional<OwnerApproval>& approval,
    Timestamp now) const {
    std::lock_guard lock(mutex_);
    return evaluate_locked(request, session, consent, approval, now);
}

IssueResult AuthorizationService::issue(
    const AuthorizationRequest& request,
    const AuthenticatedSession& session,
    const std::optional<ConsentGrant>& consent,
    const std::optional<OwnerApproval>& approval,
    Timestamp now) {
    std::lock_guard lock(mutex_);
    IssueResult result;
    if (revocation_unavailable_) {
        result.decision = {false, DenialReason::Unavailable, policy_.version, false, false};
        return result;
    }
    if (const auto prior = request_receipts_.find(request.id.value); prior != request_receipts_.end()) {
        const auto existing = receipts_.find(prior->second);
        if (existing == receipts_.end()) {
            result.decision = {false, DenialReason::InvalidReceipt, policy_.version, false, false};
            return result;
        }
        const auto& state = existing->second;
        if (state.grant.request != request || state.grant.principal != session.principal() || state.grant.session != session.id() ||
            state.grant.session_strength != session.strength() || state.grant.session_issued_at != session.issued_at() ||
            state.grant.session_expires_at != session.expires_at() || state.grant.session_channel != session.channel()) {
            result.decision = {false, DenialReason::RequestMismatch, policy_.version, state.grant.has_consent, state.grant.has_approval};
            return result;
        }
        if (state.grant.policy_version != policy_.version || request.expected_policy_version != policy_.version) {
            result.decision = {false, DenialReason::StalePolicy, policy_.version, state.grant.has_consent, state.grant.has_approval};
            return result;
        }
        if (state.revoked) {
            result.decision = {false, DenialReason::RevokedReceipt, policy_.version, state.grant.has_consent, state.grant.has_approval};
            return result;
        }
        if (state.consumed) {
            result.decision = {false, DenialReason::ReceiptReplayed, policy_.version, state.grant.has_consent, state.grant.has_approval};
            return result;
        }
        if (now < state.grant.session_issued_at) {
            result.decision = {false, DenialReason::InvalidSession, policy_.version, state.grant.has_consent, state.grant.has_approval};
            return result;
        }
        if (now >= state.grant.expires_at) {
            result.decision = {false, DenialReason::ExpiredReceipt, policy_.version, state.grant.has_consent, state.grant.has_approval};
            return result;
        }
        if (revoked_sessions_.contains(session.id().value)) {
            result.decision = {false, DenialReason::RevokedSession, policy_.version, state.grant.has_consent, state.grant.has_approval};
            return result;
        }
        if (state.grant.has_consent && revoked_consents_.contains(state.grant.consent_id.value)) {
            result.decision = {false, DenialReason::RevokedConsent, policy_.version, true, state.grant.has_approval};
            return result;
        }
        if (state.grant.has_approval && revoked_approvals_.contains(state.grant.approval_id.value)) {
            result.decision = {false, DenialReason::RevokedApproval, policy_.version, state.grant.has_consent, true};
            return result;
        }
        result.decision = {true, DenialReason::None, state.grant.policy_version, state.grant.has_consent, state.grant.has_approval};
        result.receipt.emplace(AuthorizationReceipt{ReceiptId{prior->second}});
        return result;
    }
    result.decision = evaluate_locked(request, session, consent, approval, now);
    if (!result.decision.allowed) return result;
    const auto* rule = find_rule_locked(request);
    if (!rule) {
        result.decision.allowed = false;
        result.decision.reason = DenialReason::UnknownAction;
        return result;
    }
    if (receipts_.size() >= kMaximumLedgerEntries ||
        (rule->requires_owner_approval && consumed_approvals_.size() >= kMaximumLedgerEntries) ||
        next_receipt_id_ == std::numeric_limits<std::uint64_t>::max()) {
        result.decision.allowed = false;
        result.decision.reason = DenialReason::Unavailable;
        return result;
    }
    const auto maximum_expiry = now > std::numeric_limits<Timestamp>::max() - rule->maximum_receipt_lifetime_ms
        ? std::numeric_limits<Timestamp>::max() : now + rule->maximum_receipt_lifetime_ms;
    Timestamp expires_at = std::min(maximum_expiry, session.expires_at());
    ConsentId consent_id;
    Timestamp consent_expires_at = 0;
    if (rule->requires_consent && consent) {
        expires_at = std::min(expires_at, consent->expires_at_);
        consent_id = consent->id_;
        consent_expires_at = consent->expires_at_;
    }
    ApprovalId approval_id;
    if (rule->requires_owner_approval && approval) {
        expires_at = std::min(expires_at, approval->expires_at_);
        approval_id = approval->id_;
        consumed_approvals_.insert(approval->id_.value);
    }
    if (expires_at <= now) {
        result.decision.allowed = false;
        result.decision.reason = DenialReason::ExpiredReceipt;
        return result;
    }
    const ReceiptId id{"logical-receipt-" + std::to_string(next_receipt_id_++)};
    ReceiptState state;
    state.grant.request = request;
    state.grant.principal = session.principal();
    state.grant.session = session.id();
    state.grant.session_strength = session.strength();
    state.grant.session_issued_at = session.issued_at();
    state.grant.session_expires_at = session.expires_at();
    state.grant.session_channel = session.channel();
    state.grant.policy_version = policy_.version;
    state.grant.expires_at = expires_at;
    state.grant.consent_id = std::move(consent_id);
    state.grant.consent_expires_at = consent_expires_at;
    state.grant.approval_id = std::move(approval_id);
    state.grant.has_consent = rule->requires_consent;
    state.grant.has_approval = rule->requires_owner_approval;
    receipts_.emplace(id.value, std::move(state));
    request_receipts_.emplace(request.id.value, id.value);
    result.receipt.emplace(AuthorizationReceipt{id});
    return result;
}

ConsumeResult AuthorizationService::consume(
    const AuthorizationReceipt& receipt,
    const AuthorizationRequest& request,
    const AuthenticatedSession& session,
    Timestamp now) {
    std::lock_guard lock(mutex_);
    const auto found = receipts_.find(receipt.id_.value);
    if (found == receipts_.end()) return {false, DenialReason::InvalidReceipt};
    auto& state = found->second;
    if (state.revoked) return {false, DenialReason::RevokedReceipt};
    if (state.consumed) return {false, DenialReason::ReceiptReplayed};
    if (revocation_unavailable_) return {false, DenialReason::Unavailable};
    if (now < 0) return {false, DenialReason::InvalidRequest};
    if (now < state.grant.session_issued_at) return {false, DenialReason::InvalidSession};
    if (now >= state.grant.expires_at) return {false, DenialReason::ExpiredReceipt};
    if (state.grant.policy_version != policy_.version || request.expected_policy_version != policy_.version)
        return {false, DenialReason::StalePolicy};
    if (request != state.grant.request || session.id() != state.grant.session ||
        request.session != session.id() || request.principal != session.principal() ||
        state.grant.principal != session.principal() || state.grant.session_strength != session.strength() ||
        state.grant.session_issued_at != session.issued_at() || state.grant.session_expires_at != session.expires_at() ||
        state.grant.session_channel != session.channel())
        return {false, DenialReason::RequestMismatch};
    if (!valid_session(session) || now < session.issued_at() || now >= session.expires_at())
        return {false, DenialReason::ExpiredSession};
    if (revoked_sessions_.contains(session.id().value)) return {false, DenialReason::RevokedSession};
    if (state.grant.has_consent) {
        if (now >= state.grant.consent_expires_at) return {false, DenialReason::ExpiredConsent};
        if (revoked_consents_.contains(state.grant.consent_id.value)) return {false, DenialReason::RevokedConsent};
    }
    if (state.grant.has_approval && revoked_approvals_.contains(state.grant.approval_id.value))
        return {false, DenialReason::RevokedApproval};
    state.consumed = true;
    return {true, DenialReason::None};
}

bool AuthorizationService::revoke_session(const SessionId& session) {
    if (!nonempty(session.value)) return false;
    std::lock_guard lock(mutex_);
    if (revoked_sessions_.contains(session.value)) return false;
    if (revoked_sessions_.size() >= kMaximumLedgerEntries) {
        revocation_unavailable_ = true;
        return false;
    }
    return revoked_sessions_.insert(session.value).second;
}

bool AuthorizationService::revoke_consent(const ConsentId& consent) {
    if (!nonempty(consent.value)) return false;
    std::lock_guard lock(mutex_);
    if (revoked_consents_.contains(consent.value)) return false;
    if (revoked_consents_.size() >= kMaximumLedgerEntries) {
        revocation_unavailable_ = true;
        return false;
    }
    return revoked_consents_.insert(consent.value).second;
}

bool AuthorizationService::revoke_approval(const ApprovalId& approval) {
    if (!nonempty(approval.value)) return false;
    std::lock_guard lock(mutex_);
    if (revoked_approvals_.contains(approval.value)) return false;
    if (revoked_approvals_.size() >= kMaximumLedgerEntries) {
        revocation_unavailable_ = true;
        return false;
    }
    return revoked_approvals_.insert(approval.value).second;
}

bool AuthorizationService::revoke_receipt(const ReceiptId& receipt) {
    std::lock_guard lock(mutex_);
    const auto found = receipts_.find(receipt.value);
    if (found == receipts_.end() || found->second.consumed || found->second.revoked) return false;
    found->second.revoked = true;
    return true;
}

void AuthorizationService::replace_policy(PolicySnapshot policy) {
    validate_policy(policy);
    std::lock_guard lock(mutex_);
    if (policy.version == policy_.version)
        throw std::invalid_argument("policy replacement must use a new version");
    policy_ = std::move(policy);
}

const char* to_string(DenialReason reason) noexcept {
    switch (reason) {
    case DenialReason::None: return "none";
    case DenialReason::InvalidRequest: return "invalid_request";
    case DenialReason::UnknownAction: return "unknown_action";
    case DenialReason::StalePolicy: return "stale_policy";
    case DenialReason::InvalidSession: return "invalid_session";
    case DenialReason::ExpiredSession: return "expired_session";
    case DenialReason::RevokedSession: return "revoked_session";
    case DenialReason::InsufficientAuthentication: return "insufficient_authentication";
    case DenialReason::ConsentRequired: return "consent_required";
    case DenialReason::InvalidConsent: return "invalid_consent";
    case DenialReason::ExpiredConsent: return "expired_consent";
    case DenialReason::RevokedConsent: return "revoked_consent";
    case DenialReason::ApprovalRequired: return "approval_required";
    case DenialReason::InvalidApproval: return "invalid_approval";
    case DenialReason::ExpiredApproval: return "expired_approval";
    case DenialReason::RevokedApproval: return "revoked_approval";
    case DenialReason::ApprovalReplayed: return "approval_replayed";
    case DenialReason::InvalidReceipt: return "invalid_receipt";
    case DenialReason::ExpiredReceipt: return "expired_receipt";
    case DenialReason::RevokedReceipt: return "revoked_receipt";
    case DenialReason::ReceiptReplayed: return "receipt_replayed";
    case DenialReason::RequestMismatch: return "request_mismatch";
    case DenialReason::Unavailable: return "unavailable";
    }
    return "unknown";
}

} // namespace sovereign::governance
