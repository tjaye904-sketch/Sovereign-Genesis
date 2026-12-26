#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sovereign::governance {

namespace testing { class AuthorityFixture; }

using Timestamp = std::int64_t; // Unix milliseconds; injected by caller in this testable core.

struct PrincipalId { std::string value; friend bool operator==(const PrincipalId&, const PrincipalId&) = default; };
struct SessionId { std::string value; friend bool operator==(const SessionId&, const SessionId&) = default; };
struct RequestId { std::string value; friend bool operator==(const RequestId&, const RequestId&) = default; };
struct ActionId { std::string value; friend bool operator==(const ActionId&, const ActionId&) = default; };
struct PurposeId { std::string value; friend bool operator==(const PurposeId&, const PurposeId&) = default; };
struct PolicyVersion { std::string value; friend bool operator==(const PolicyVersion&, const PolicyVersion&) = default; };
struct ConsentId { std::string value; friend bool operator==(const ConsentId&, const ConsentId&) = default; };
struct ApprovalId { std::string value; friend bool operator==(const ApprovalId&, const ApprovalId&) = default; };
struct ReceiptId { std::string value; friend bool operator==(const ReceiptId&, const ReceiptId&) = default; };

struct ResourceRef {
    std::string type;
    std::string id;
    friend bool operator==(const ResourceRef&, const ResourceRef&) = default;
};

// Ordered key/value scope makes equality deterministic. Values are exact, not patterns.
using Scope = std::map<std::string, std::string>;

enum class AuthenticationStrength : std::uint8_t {
    None = 0,
    Password = 1,
    Passkey = 2,
    RiskStepUp = 3
};

class AuthenticatedSession final {
public:
    AuthenticatedSession(const AuthenticatedSession&) = default;
    AuthenticatedSession(AuthenticatedSession&&) noexcept = default;
    AuthenticatedSession& operator=(const AuthenticatedSession&) = default;
    AuthenticatedSession& operator=(AuthenticatedSession&&) noexcept = default;

    [[nodiscard]] const PrincipalId& principal() const noexcept { return principal_; }
    [[nodiscard]] const SessionId& id() const noexcept { return id_; }
    [[nodiscard]] AuthenticationStrength strength() const noexcept { return strength_; }
    [[nodiscard]] Timestamp issued_at() const noexcept { return issued_at_; }
    [[nodiscard]] Timestamp expires_at() const noexcept { return expires_at_; }
    [[nodiscard]] const std::string& channel() const noexcept { return channel_; }

private:
    AuthenticatedSession() = default;
    PrincipalId principal_;
    SessionId id_;
    AuthenticationStrength strength_{AuthenticationStrength::None};
    Timestamp issued_at_{0};
    Timestamp expires_at_{0};
    std::string channel_;
    friend class testing::AuthorityFixture;
};

class ConsentGrant final {
public:
    ConsentGrant(const ConsentGrant&) = default;
    ConsentGrant(ConsentGrant&&) noexcept = default;
    ConsentGrant& operator=(const ConsentGrant&) = default;
    ConsentGrant& operator=(ConsentGrant&&) noexcept = default;

    [[nodiscard]] const ConsentId& id() const noexcept { return id_; }
    [[nodiscard]] Timestamp expires_at() const noexcept { return expires_at_; }

private:
    ConsentGrant() = default;
    ConsentId id_;
    PrincipalId principal_;
    SessionId session_;
    ResourceRef resource_;
    PurposeId purpose_;
    Scope scope_;
    Timestamp issued_at_{0};
    Timestamp expires_at_{0};
    friend class testing::AuthorityFixture;
    friend class AuthorizationService;
};

struct AuthorizationRequest {
    RequestId id;
    PrincipalId principal;
    SessionId session;
    ActionId action;
    ResourceRef resource;
    PurposeId purpose;
    Scope scope;
    std::string environment;
    std::string target_binding;
    PolicyVersion expected_policy_version;
    friend bool operator==(const AuthorizationRequest&, const AuthorizationRequest&) = default;
};

class OwnerApproval final {
public:
    OwnerApproval(const OwnerApproval&) = default;
    OwnerApproval(OwnerApproval&&) noexcept = default;
    OwnerApproval& operator=(const OwnerApproval&) = default;
    OwnerApproval& operator=(OwnerApproval&&) noexcept = default;

    [[nodiscard]] const ApprovalId& id() const noexcept { return id_; }
    [[nodiscard]] Timestamp expires_at() const noexcept { return expires_at_; }

private:
    OwnerApproval() = default;
    ApprovalId id_;
    PrincipalId approver_;
    SessionId session_;
    AuthorizationRequest request_;
    Timestamp issued_at_{0};
    Timestamp expires_at_{0};
    std::string nonce_;
    friend class testing::AuthorityFixture;
    friend class AuthorizationService;
};

struct PolicyRule {
    ActionId action;
    std::string resource_type;
    PurposeId purpose;
    PrincipalId required_approver; // Explicit owner principal; distinct from the requesting actor.
    std::set<std::string> allowed_resource_ids;
    std::map<std::string, std::set<std::string>> allowed_scope_values;
    AuthenticationStrength minimum_strength{AuthenticationStrength::Passkey};
    bool requires_consent{false};
    bool requires_owner_approval{false};
    Timestamp maximum_receipt_lifetime_ms{30'000};
};

struct PolicySnapshot {
    PolicyVersion version;
    std::vector<PolicyRule> rules;
};

enum class DenialReason : std::uint8_t {
    None = 0,
    InvalidRequest,
    UnknownAction,
    StalePolicy,
    InvalidSession,
    ExpiredSession,
    RevokedSession,
    InsufficientAuthentication,
    ConsentRequired,
    InvalidConsent,
    ExpiredConsent,
    RevokedConsent,
    ApprovalRequired,
    InvalidApproval,
    ExpiredApproval,
    RevokedApproval,
    ApprovalReplayed,
    InvalidReceipt,
    ExpiredReceipt,
    RevokedReceipt,
    ReceiptReplayed,
    RequestMismatch,
    Unavailable
};

struct PolicyDecision {
    bool allowed{false};
    DenialReason reason{DenialReason::Unavailable};
    PolicyVersion policy_version;
    bool requires_consent{false};
    bool requires_owner_approval{false};
};

class AuthorizationReceipt final {
public:
    AuthorizationReceipt(const AuthorizationReceipt&) = default;
    AuthorizationReceipt(AuthorizationReceipt&&) noexcept = default;
    AuthorizationReceipt& operator=(const AuthorizationReceipt&) = default;
    AuthorizationReceipt& operator=(AuthorizationReceipt&&) noexcept = default;
    [[nodiscard]] const ReceiptId& id() const noexcept { return id_; }

private:
    explicit AuthorizationReceipt(ReceiptId id) : id_(std::move(id)) {}
    ReceiptId id_;
    friend class AuthorizationService;
};

struct IssueResult {
    PolicyDecision decision;
    std::optional<AuthorizationReceipt> receipt;
};

struct ConsumeResult {
    bool allowed{false};
    DenialReason reason{DenialReason::Unavailable};
};

class AuthorizationService final {
public:
    explicit AuthorizationService(PolicySnapshot policy);
    AuthorizationService(const AuthorizationService&) = delete;
    AuthorizationService& operator=(const AuthorizationService&) = delete;

    [[nodiscard]] PolicyDecision evaluate(
        const AuthorizationRequest& request,
        const AuthenticatedSession& session,
        const std::optional<ConsentGrant>& consent,
        const std::optional<OwnerApproval>& approval,
        Timestamp now) const;

    [[nodiscard]] IssueResult issue(
        const AuthorizationRequest& request,
        const AuthenticatedSession& session,
        const std::optional<ConsentGrant>& consent,
        const std::optional<OwnerApproval>& approval,
        Timestamp now);

    [[nodiscard]] ConsumeResult consume(
        const AuthorizationReceipt& receipt,
        const AuthorizationRequest& request,
        const AuthenticatedSession& session,
        Timestamp now);

    [[nodiscard]] bool revoke_session(const SessionId& session);
    [[nodiscard]] bool revoke_consent(const ConsentId& consent);
    [[nodiscard]] bool revoke_approval(const ApprovalId& approval);
    [[nodiscard]] bool revoke_receipt(const ReceiptId& receipt);
    void replace_policy(PolicySnapshot policy);

private:
    struct CapabilityGrant {
        AuthorizationRequest request;
        PrincipalId principal;
        SessionId session;
        AuthenticationStrength session_strength{AuthenticationStrength::None};
        Timestamp session_issued_at{0};
        Timestamp session_expires_at{0};
        std::string session_channel;
        PolicyVersion policy_version;
        Timestamp expires_at{0};
        ConsentId consent_id;
        Timestamp consent_expires_at{0};
        ApprovalId approval_id;
        bool has_consent{false};
        bool has_approval{false};
    };
    struct ReceiptState {
        CapabilityGrant grant;
        bool consumed{false};
        bool revoked{false};
    };

    [[nodiscard]] PolicyDecision evaluate_locked(
        const AuthorizationRequest& request,
        const AuthenticatedSession& session,
        const std::optional<ConsentGrant>& consent,
        const std::optional<OwnerApproval>& approval,
        Timestamp now) const;
    [[nodiscard]] const PolicyRule* find_rule_locked(const AuthorizationRequest& request) const;
    static void validate_policy(const PolicySnapshot& policy);

    mutable std::mutex mutex_;
    PolicySnapshot policy_;
    std::unordered_set<std::string> revoked_sessions_;
    std::unordered_set<std::string> revoked_consents_;
    std::unordered_set<std::string> revoked_approvals_;
    std::unordered_set<std::string> consumed_approvals_;
    std::unordered_map<std::string, ReceiptState> receipts_;
    std::unordered_map<std::string, std::string> request_receipts_;
    bool revocation_unavailable_{false};
    std::uint64_t next_receipt_id_{1};
};

[[nodiscard]] const char* to_string(DenialReason reason) noexcept;

} // namespace sovereign::governance
