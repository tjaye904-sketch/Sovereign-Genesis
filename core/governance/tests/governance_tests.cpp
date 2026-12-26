#include "sovereign/governance.hpp"
#include "governance_test_fixture.hpp"

#include <atomic>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sovereign::governance;
using sovereign::governance::testing::AuthorityFixture;

namespace {
constexpr Timestamp kNow = 2'000;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

PolicySnapshot policy(bool consent = false, bool approval = false, Timestamp ttl = 5'000) {
    PolicyRule rule;
    rule.action = {"file.read"};
    rule.resource_type = "file";
    rule.purpose = {"owner-review"};
    if (approval) rule.required_approver = {"owner-1"};
    rule.allowed_resource_ids = {"/tmp/report.txt"};
    rule.allowed_scope_values = {{"mode", {"read"}}, {"path", {"/tmp/report.txt"}}};
    rule.minimum_strength = AuthenticationStrength::Passkey;
    rule.requires_consent = consent;
    rule.requires_owner_approval = approval;
    rule.maximum_receipt_lifetime_ms = ttl;
    return {{"policy-v1"}, {rule}};
}

AuthorizationRequest request() {
    AuthorizationRequest value;
    value.id = {"request-1"};
    value.principal = {"agent-1"};
    value.session = {"agent-session-1"};
    value.action = {"file.read"};
    value.resource = {"file", "/tmp/report.txt"};
    value.purpose = {"owner-review"};
    value.scope = {{"mode", "read"}, {"path", "/tmp/report.txt"}};
    value.environment = "local-test";
    value.target_binding = "canonical-test-binding-A";
    value.expected_policy_version = {"policy-v1"};
    return value;
}

AuthenticatedSession session(
    AuthenticationStrength strength = AuthenticationStrength::Passkey,
    Timestamp expires = 100'000) {
    return AuthorityFixture::session({"agent-1"}, {"agent-session-1"}, strength, 1'000, expires);
}

ConsentGrant consent(Timestamp expires = 90'000) {
    return AuthorityFixture::consent(
        {"consent-1"}, {"agent-1"}, {"agent-session-1"}, {"file", "/tmp/report.txt"},
        {"owner-review"}, {{"mode", "read"}, {"path", "/tmp/report.txt"}}, 1'500, expires);
}

OwnerApproval approval(const AuthorizationRequest& req, Timestamp expires = 80'000) {
    return AuthorityFixture::approval(
        {"approval-1"}, {"owner-1"}, {"owner-session-1"}, req, 1'500, expires, "nonce-1");
}

void test_public_authority_types_are_not_default_constructible() {
    static_assert(!std::is_default_constructible_v<AuthenticatedSession>);
    static_assert(!std::is_default_constructible_v<ConsentGrant>);
    static_assert(!std::is_default_constructible_v<OwnerApproval>);
    static_assert(!std::is_default_constructible_v<AuthorizationReceipt>);
    require(true, "opaque authority types compile with private default constructors");
}

void test_default_deny_unknown_action_and_policy() {
    AuthorizationService service(policy());
    auto req = request();
    auto owner_session = session();
    req.action = {"shell.execute"};
    const auto unknown = service.evaluate(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(!unknown.allowed && unknown.reason == DenialReason::UnknownAction,
        "unknown action must default deny");
    req = request();
    req.expected_policy_version = {"policy-stale"};
    const auto stale = service.evaluate(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(!stale.allowed && stale.reason == DenialReason::StalePolicy,
        "stale policy version must deny");
}

void test_session_binding_expiry_revocation_and_strength() {
    AuthorizationService service(policy());
    const auto req = request();
    auto weak = session(AuthenticationStrength::Password);
    auto result = service.evaluate(req, weak, std::nullopt, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::InsufficientAuthentication,
        "insufficient authentication strength must deny");

    auto expired = session(AuthenticationStrength::Passkey, 1'999);
    result = service.evaluate(req, expired, std::nullopt, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::ExpiredSession,
        "expired session must deny");

    auto mismatched = AuthorityFixture::session({"other-agent"}, {"agent-session-1"},
        AuthenticationStrength::Passkey, 1'000, 100'000);
    result = service.evaluate(req, mismatched, std::nullopt, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::InvalidSession,
        "principal mismatch must deny");

    auto owner_session = session();
    require(service.revoke_session(owner_session.id()), "session revocation recorded");
    result = service.evaluate(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::RevokedSession,
        "revoked session must deny");
}

void test_exact_scope_and_request_validation() {
    AuthorizationService service(policy());
    const auto owner_session = session();
    auto req = request();
    req.scope["shell"] = "true";
    auto result = service.evaluate(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::InvalidRequest,
        "scope key outside policy must deny");
    req = request();
    req.scope["path"] = "*";
    result = service.evaluate(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::InvalidRequest,
        "scope values must match explicit policy constraints; wildcard expansion is not allowed");
    req = request();
    req.resource.id = "/tmp/unlisted.txt";
    result = service.evaluate(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::InvalidRequest,
        "resource outside exact policy allow-list must deny");
}

void test_consent_is_required_and_exactly_bound() {
    AuthorizationService service(policy(true, false));
    const auto owner_session = session();
    const auto req = request();
    auto result = service.evaluate(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::ConsentRequired,
        "missing consent must deny");

    auto wrong_purpose = AuthorityFixture::consent(
        {"consent-wrong"}, {"agent-1"}, {"agent-session-1"}, {"file", "/tmp/report.txt"},
        {"different-purpose"}, {{"mode", "read"}, {"path", "/tmp/report.txt"}}, 1'500, 90'000);
    result = service.evaluate(req, owner_session, wrong_purpose, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::InvalidConsent,
        "wrong-purpose consent must deny");

    auto narrow = AuthorityFixture::consent(
        {"consent-narrow"}, {"agent-1"}, {"agent-session-1"}, {"file", "/tmp/report.txt"},
        {"owner-review"}, {{"mode", "metadata-only"}}, 1'500, 90'000);
    result = service.evaluate(req, owner_session, narrow, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::InvalidConsent,
        "consent scope that does not cover request must deny");

    auto valid = consent();
    result = service.evaluate(req, owner_session, valid, std::nullopt, kNow);
    require(result.allowed, "exact purpose/resource/scope consent permits policy evaluation");

    auto expired = consent(1'999);
    result = service.evaluate(req, owner_session, expired, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::ExpiredConsent,
        "expired consent must deny");

    auto issued = service.issue(req, owner_session, valid, std::nullopt, kNow);
    require(issued.receipt.has_value(), "valid consent allows logical receipt issuance");
    require(service.revoke_consent(valid.id()), "consent revocation recorded");
    const auto consumed = service.consume(*issued.receipt, req, owner_session, kNow + 1);
    require(!consumed.allowed && consumed.reason == DenialReason::RevokedConsent,
        "revoked consent invalidates unconsumed receipt");
}

void test_owner_approval_binds_exact_request_and_is_one_use() {
    AuthorizationService service(policy(false, true));
    const auto owner_session = session();
    const auto req = request();
    auto result = service.evaluate(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(!result.allowed && result.reason == DenialReason::ApprovalRequired,
        "missing owner approval must deny");

    auto wrong_owner = AuthorityFixture::approval(
        {"approval-wrong-owner"}, {"other-owner"}, {"other-owner-session"}, req,
        1'500, 80'000, "nonce-wrong-owner");
    result = service.evaluate(req, owner_session, std::nullopt, wrong_owner, kNow);
    require(!result.allowed && result.reason == DenialReason::InvalidApproval,
        "approval from a principal other than the policy-designated owner must deny");

    auto wrong = req;
    wrong.target_binding = "canonical-test-binding-B";
    auto mismatched_approval = approval(wrong);
    result = service.evaluate(req, owner_session, std::nullopt, mismatched_approval, kNow);
    require(!result.allowed && result.reason == DenialReason::InvalidApproval,
        "approval for a different exact request must deny");

    auto expired = approval(req, 1'999);
    result = service.evaluate(req, owner_session, std::nullopt, expired, kNow);
    require(!result.allowed && result.reason == DenialReason::ExpiredApproval,
        "expired owner approval must deny");

    auto revoked = AuthorityFixture::approval(
        {"approval-revoked"}, {"owner-1"}, {"owner-session-1"}, req, 1'500, 80'000, "nonce-revoked");
    require(service.revoke_approval(revoked.id()), "approval revocation recorded");
    result = service.evaluate(req, owner_session, std::nullopt, revoked, kNow);
    require(!result.allowed && result.reason == DenialReason::RevokedApproval,
        "revoked owner approval must deny");

    auto valid = approval(req);
    auto issued = service.issue(req, owner_session, std::nullopt, valid, kNow);
    require(issued.receipt.has_value(), "exact owner approval permits logical receipt issuance");
    auto second_issue = service.issue(req, owner_session, std::nullopt, valid, kNow + 1);
    require(second_issue.receipt && second_issue.receipt->id() == issued.receipt->id(),
        "same request retry returns the same receipt rather than issuing a duplicate");
    auto consumed = service.consume(*issued.receipt, req, owner_session, kNow + 2);
    require(consumed.allowed, "receipt issued from owner approval can be consumed once");
    auto after_consumption = service.issue(req, owner_session, std::nullopt, valid, kNow + 3);
    require(!after_consumption.receipt && after_consumption.decision.reason == DenialReason::ReceiptReplayed,
        "consumed request cannot mint another receipt from the same approval");
}

void test_receipt_is_exact_scope_short_lived_revocable_and_one_use() {
    AuthorizationService service(policy(false, false, 1'000));
    const auto req = request();
    const auto owner_session = session();
    auto issued = service.issue(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(issued.receipt.has_value(), "valid request issues logical receipt");

    auto changed = req;
    changed.resource.id = "/tmp/other.txt";
    auto mismatch = service.consume(*issued.receipt, changed, owner_session, kNow + 1);
    require(!mismatch.allowed && mismatch.reason == DenialReason::RequestMismatch,
        "changed target cannot consume receipt");

    auto expired = service.consume(*issued.receipt, req, owner_session, kNow + 1'000);
    require(!expired.allowed && expired.reason == DenialReason::ExpiredReceipt,
        "receipt expires at the exact deadline");

    auto req2 = req;
    req2.id = {"request-2"};
    auto issued2 = service.issue(req2, owner_session, std::nullopt, std::nullopt, kNow);
    require(issued2.receipt.has_value(), "new request id receives a new receipt");
    require(service.revoke_receipt(issued2.receipt->id()), "receipt revocation recorded");
    auto revoked = service.consume(*issued2.receipt, req2, owner_session, kNow + 1);
    require(!revoked.allowed && revoked.reason == DenialReason::RevokedReceipt,
        "revoked receipt cannot be consumed");

    auto req3 = req;
    req3.id = {"request-3"};
    auto issued3 = service.issue(req3, owner_session, std::nullopt, std::nullopt, kNow);
    require(issued3.receipt.has_value(), "third request id receives a new receipt");
    auto consumed = service.consume(*issued3.receipt, req3, owner_session, kNow + 1);
    require(consumed.allowed, "valid receipt consumes once");
    auto replay = service.consume(*issued3.receipt, req3, owner_session, kNow + 2);
    require(!replay.allowed && replay.reason == DenialReason::ReceiptReplayed,
        "consumed receipt replay is denied");
    require(!service.revoke_receipt(issued3.receipt->id()), "consumed receipt cannot be retroactively revoked");
}

void test_issue_is_idempotent_for_same_request_and_rejects_key_reuse() {
    AuthorizationService service(policy());
    const auto req = request();
    const auto owner_session = session();
    auto first = service.issue(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(first.receipt.has_value(), "first issue returns receipt");
    auto retry = service.issue(req, owner_session, std::nullopt, std::nullopt, kNow + 1);
    require(retry.receipt.has_value() && retry.receipt->id() == first.receipt->id(),
        "same request id and exact request return the original receipt");
    auto changed = req;
    changed.target_binding = "different-payload-binding";
    auto collision = service.issue(changed, owner_session, std::nullopt, std::nullopt, kNow + 1);
    require(!collision.receipt && collision.decision.reason == DenialReason::RequestMismatch,
        "same id with changed request cannot create a second receipt");
}

void test_approval_revocation_invalidates_outstanding_receipt() {
    AuthorizationService service(policy(false, true));
    const auto req = request();
    const auto owner_session = session();
    auto valid = approval(req);
    auto issued = service.issue(req, owner_session, std::nullopt, valid, kNow);
    require(issued.receipt.has_value(), "approval revocation fixture receipt issued");
    require(service.revoke_approval(valid.id()), "approval revocation accepted");
    const auto result = service.consume(*issued.receipt, req, owner_session, kNow + 1);
    require(!result.allowed && result.reason == DenialReason::RevokedApproval,
        "approval revocation invalidates outstanding receipt");
}

void test_session_revocation_invalidates_outstanding_receipt() {
    AuthorizationService service(policy());
    const auto req = request();
    const auto owner_session = session();
    auto issued = service.issue(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(issued.receipt.has_value(), "session revocation fixture receipt issued");
    require(service.revoke_session(owner_session.id()), "session revocation accepted");
    const auto result = service.consume(*issued.receipt, req, owner_session, kNow + 1);
    require(!result.allowed && result.reason == DenialReason::RevokedSession,
        "session revocation invalidates outstanding receipt");
}

void test_policy_change_invalidates_receipt() {
    AuthorizationService service(policy());
    const auto req = request();
    const auto owner_session = session();
    auto issued = service.issue(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(issued.receipt.has_value(), "receipt issued under policy v1");
    auto next_policy = policy();
    next_policy.version = {"policy-v2"};
    service.replace_policy(std::move(next_policy));
    const auto result = service.consume(*issued.receipt, req, owner_session, kNow + 1);
    require(!result.allowed && result.reason == DenialReason::StalePolicy,
        "policy replacement invalidates outstanding receipt");
}

void test_concurrent_receipt_consumption_has_one_winner() {
    AuthorizationService service(policy());
    const auto req = request();
    const auto owner_session = session();
    auto issued = service.issue(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(issued.receipt.has_value(), "concurrency fixture receipt issued");
    std::vector<ConsumeResult> results(2);
    std::thread first([&] { results[0] = service.consume(*issued.receipt, req, owner_session, kNow + 1); });
    std::thread second([&] { results[1] = service.consume(*issued.receipt, req, owner_session, kNow + 1); });
    first.join();
    second.join();
    const int allowed = static_cast<int>(results[0].allowed) + static_cast<int>(results[1].allowed);
    require(allowed == 1, "exactly one concurrent receipt consumer succeeds");
    const auto denied = results[0].allowed ? results[1] : results[0];
    require(denied.reason == DenialReason::ReceiptReplayed,
        "losing concurrent consumer receives replay denial");
}

void test_concurrent_approval_isolation() {
    auto configured = policy(false, true);
    configured.rules.front().allowed_resource_ids.insert("/tmp/other.txt");
    configured.rules.front().allowed_scope_values["path"].insert("/tmp/other.txt");
    AuthorizationService service(std::move(configured));
    const auto owner_session = session();
    auto first_request = request();
    auto second_request = request();
    second_request.id = {"request-2"};
    second_request.resource.id = "/tmp/other.txt";
    second_request.scope["path"] = "/tmp/other.txt";
    second_request.target_binding = "canonical-test-binding-B";
    const auto first_approval = AuthorityFixture::approval(
        {"approval-1"}, {"owner-1"}, {"owner-session-1"}, first_request, 1'500, 80'000, "nonce-A");
    const auto second_approval = AuthorityFixture::approval(
        {"approval-2"}, {"owner-1"}, {"owner-session-1"}, second_request, 1'500, 80'000, "nonce-B");
    IssueResult first_result;
    IssueResult second_result;
    std::thread first([&] {
        first_result = service.issue(first_request, owner_session, std::nullopt, first_approval, kNow);
    });
    std::thread second([&] {
        second_result = service.issue(second_request, owner_session, std::nullopt, second_approval, kNow);
    });
    first.join();
    second.join();
    require(first_result.receipt.has_value() && second_result.receipt.has_value(),
        "two independent approvals issue separate receipts concurrently");
    const auto cross_use = service.consume(*first_result.receipt, second_request, owner_session, kNow + 1);
    require(!cross_use.allowed && cross_use.reason == DenialReason::RequestMismatch,
        "receipt from request A cannot be used for request B");
    require(service.consume(*first_result.receipt, first_request, owner_session, kNow + 1).allowed,
        "request A receipt remains bound to request A");
    require(service.consume(*second_result.receipt, second_request, owner_session, kNow + 1).allowed,
        "request B receipt remains bound to request B");
}

void test_revocation_and_consumption_are_serialized() {
    AuthorizationService service(policy());
    const auto req = request();
    const auto owner_session = session();
    auto issued = service.issue(req, owner_session, std::nullopt, std::nullopt, kNow);
    require(issued.receipt.has_value(), "race fixture receipt issued");
    ConsumeResult consumed;
    bool revoked = false;
    std::thread consumer([&] { consumed = service.consume(*issued.receipt, req, owner_session, kNow + 1); });
    std::thread revoker([&] { revoked = service.revoke_receipt(issued.receipt->id()); });
    consumer.join();
    revoker.join();
    if (consumed.allowed) {
        require(!revoked, "consumption winning serialization prevents later revocation");
    } else {
        require(revoked && consumed.reason == DenialReason::RevokedReceipt,
            "revocation winning serialization blocks consumption");
    }
}

void test_policy_configuration_rejects_ambiguous_rules() {
    auto invalid = policy();
    invalid.rules.push_back(invalid.rules.front());
    bool threw = false;
    try { AuthorizationService service(std::move(invalid)); }
    catch (const std::invalid_argument&) { threw = true; }
    require(threw, "duplicate policy rule must be rejected");
    auto missing_resource = policy();
    missing_resource.rules.front().allowed_resource_ids.clear();
    threw = false;
    try { AuthorizationService service(std::move(missing_resource)); }
    catch (const std::invalid_argument&) { threw = true; }
    require(threw, "policy without explicit resource allow-list must be rejected");
    require(std::string(to_string(DenialReason::StalePolicy)) == "stale_policy",
        "denial reason has stable diagnostic text");
}

} // namespace

int main() {
    try {
        test_public_authority_types_are_not_default_constructible();
        test_default_deny_unknown_action_and_policy();
        test_session_binding_expiry_revocation_and_strength();
        test_exact_scope_and_request_validation();
        test_consent_is_required_and_exactly_bound();
        test_owner_approval_binds_exact_request_and_is_one_use();
        test_receipt_is_exact_scope_short_lived_revocable_and_one_use();
        test_issue_is_idempotent_for_same_request_and_rejects_key_reuse();
        test_approval_revocation_invalidates_outstanding_receipt();
        test_session_revocation_invalidates_outstanding_receipt();
        test_policy_change_invalidates_receipt();
        test_concurrent_receipt_consumption_has_one_winner();
        test_concurrent_approval_isolation();
        test_revocation_and_consumption_are_serialized();
        test_policy_configuration_rejects_ambiguous_rules();
        std::cout << "PASS: governance default-deny, session, consent, approval, receipt, replay, revocation, concurrency\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
