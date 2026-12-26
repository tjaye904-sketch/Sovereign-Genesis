#include "governance_service.hpp"
#include "test_require.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace sovereign::governance;

int main()
{
    const auto dir =
        std::filesystem::temp_directory_path() / "sovereign_gov_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    PrincipalId requester{};
    requester.bytes[0] = 1;
    PrincipalId owner{};
    owner.bytes[0] = 2;
    PrincipalId approver{};
    approver.bytes[0] = 3;

    DecisionId id{};
    DecisionId auto_id{};
    std::uint64_t approval_time{0};
    std::uint64_t auto_approval_time{0};
    {
        GovernanceService gov;
        REQUIRE(gov.Open(dir) == GovernanceError::Ok);
        auto req = gov.RequestDecision(
            requester, "deploy", "ship v1", "evidence://1");
        REQUIRE(req.Ok());
        id = req.value;
        auto pending = gov.ListPending();
        REQUIRE(pending.Ok());
        REQUIRE(pending.value.size() == 1);

        auto denied = gov.Approve(requester, false, id, "no");
        REQUIRE(denied.error == GovernanceError::Unauthorized);

        REQUIRE(gov.Approve(approver, GovernanceRole::Owner, id, "looks good").Ok());
        auto got = gov.Get(id);
        REQUIRE(got.Ok());
        REQUIRE(got.value.status == DecisionStatus::Approved);
        REQUIRE(got.value.resolved_by_role == GovernanceRole::Owner);
        REQUIRE(got.value.resolved_by.bytes == approver.bytes);
        REQUIRE(!got.value.is_auto_approved);
        approval_time = got.value.resolved_unix_seconds;

        REQUIRE(gov.Revoke(owner, GovernanceRole::Owner, id, "").error ==
            GovernanceError::InvalidArgument);
        REQUIRE(gov.Revoke(requester, GovernanceRole::Guest, id, "unauthorized revoke").error ==
            GovernanceError::Unauthorized);
        auto still_approved = gov.Get(id);
        REQUIRE(still_approved.Ok());
        REQUIRE(still_approved.value.status == DecisionStatus::Approved);

        REQUIRE(gov.Revoke(owner, GovernanceRole::Owner, id,
            "Owner withdrew approval after review").Ok());
        auto revoked = gov.Get(id);
        REQUIRE(revoked.Ok());
        REQUIRE(revoked.value.status == DecisionStatus::Cancelled);
        REQUIRE(revoked.value.resolved_by.bytes == approver.bytes);
        REQUIRE(revoked.value.resolution_reason == "looks good");
        REQUIRE(revoked.value.resolved_unix_seconds == approval_time);
        REQUIRE(revoked.value.resolved_by_role == GovernanceRole::Owner);
        REQUIRE(!revoked.value.is_auto_approved);
        REQUIRE(revoked.value.revoked_by.bytes == owner.bytes);
        REQUIRE(revoked.value.revocation_reason == "Owner withdrew approval after review");
        REQUIRE(revoked.value.revoked_unix_seconds >= approval_time);
        REQUIRE(revoked.value.revoked_by_role == GovernanceRole::Owner);
        REQUIRE(gov.Revoke(owner, GovernanceRole::Owner, id, "duplicate revoke").error ==
            GovernanceError::InvalidState);

        GovernanceRule auto_rule;
        auto_rule.action = "owner-auto-test";
        auto_rule.allow_auto_approval = true;
        auto_rule.minimum_auto_approve_role = GovernanceRole::Owner;
        auto_rule.minimum_approval_authority_role = GovernanceRole::Owner;
        gov.SetRule(auto_rule);
        auto automatic = gov.RequestDecision(
            owner, GovernanceRole::Owner, "owner-auto-test", "auto request", "evidence://auto");
        REQUIRE(automatic.Ok());
        auto_id = automatic.value;
        auto automatic_decision = gov.Get(automatic.value);
        REQUIRE(automatic_decision.Ok());
        REQUIRE(automatic_decision.value.status == DecisionStatus::Approved);
        REQUIRE(automatic_decision.value.resolved_by_role == GovernanceRole::Owner);
        REQUIRE(automatic_decision.value.is_auto_approved);
        auto_approval_time = automatic_decision.value.resolved_unix_seconds;
        REQUIRE(gov.Revoke(owner, GovernanceRole::Owner, auto_id,
            "Owner withdrew automatic approval").Ok());
        auto revoked_automatic = gov.Get(auto_id);
        REQUIRE(revoked_automatic.Ok());
        REQUIRE(revoked_automatic.value.status == DecisionStatus::Cancelled);
        REQUIRE(revoked_automatic.value.is_auto_approved);
        REQUIRE(revoked_automatic.value.resolution_reason == "auto-approved by rule");
        REQUIRE(revoked_automatic.value.resolved_unix_seconds == auto_approval_time);
        REQUIRE(revoked_automatic.value.revocation_reason == "Owner withdrew automatic approval");
        gov.Close();
        REQUIRE(gov.Get(id).error == GovernanceError::InvalidState);
        REQUIRE(gov.Revoke(owner, GovernanceRole::Owner, auto_id, "closed service revoke").error == GovernanceError::InvalidState);
    }
    {
        GovernanceService gov;
        REQUIRE(gov.Open(dir) == GovernanceError::Ok);
        auto got = gov.Get(id);
        REQUIRE(got.Ok());
        REQUIRE(got.value.status == DecisionStatus::Cancelled);
        REQUIRE(got.value.resolved_by.bytes == approver.bytes);
        REQUIRE(got.value.resolution_reason == "looks good");
        REQUIRE(got.value.resolved_unix_seconds == approval_time);
        REQUIRE(got.value.revoked_by.bytes == owner.bytes);
        REQUIRE(got.value.revocation_reason == "Owner withdrew approval after review");
        REQUIRE(got.value.revoked_unix_seconds >= approval_time);
        REQUIRE(got.value.revoked_by_role == GovernanceRole::Owner);
        auto automatic = gov.Get(auto_id);
        REQUIRE(automatic.Ok());
        REQUIRE(automatic.value.status == DecisionStatus::Cancelled);
        REQUIRE(automatic.value.resolved_by.bytes == owner.bytes);
        REQUIRE(automatic.value.resolution_reason == "auto-approved by rule");
        REQUIRE(automatic.value.is_auto_approved);
        REQUIRE(automatic.value.revoked_by.bytes == owner.bytes);
        REQUIRE(automatic.value.revocation_reason == "Owner withdrew automatic approval");
        gov.Close();
    }

    const auto legacy_dir = std::filesystem::temp_directory_path() / "sovereign_gov_legacy_test";
    std::filesystem::remove_all(legacy_dir, ec);
    std::filesystem::create_directories(legacy_dir, ec);
    {
        std::ofstream legacy(legacy_dir / "decisions.dat");
        legacy << "00000000000000000000000000000001|00000000000000000000000000000002|legacy-action|legacy summary|legacy evidence|2|00000000000000000000000000000003|legacy approval|1|2|0\n";
        legacy << "00000000000000000000000000000002|00000000000000000000000000000002|legacy-auto|legacy auto|legacy evidence|2|00000000000000000000000000000002|auto-approved by rule|1|1|0\n";
        legacy << "00000000000000000000000000000003|00000000000000000000000000000002|legacy-override|legacy override|legacy evidence|2|00000000000000000000000000000003|owner override|1|2|1\n";
    }
    {
        GovernanceService legacy;
        REQUIRE(legacy.Open(legacy_dir) == GovernanceError::Ok);
        DecisionId legacy_approval{};
        legacy_approval.bytes[15] = 1;
        auto old_approval = legacy.Get(legacy_approval);
        REQUIRE(old_approval.Ok());
        REQUIRE(old_approval.value.resolved_by_role == GovernanceRole::Guest);
        REQUIRE(!old_approval.value.is_auto_approved);
        REQUIRE(old_approval.value.revoked_by.bytes == PrincipalId{}.bytes);
        REQUIRE(old_approval.value.revocation_reason.empty());
        REQUIRE(old_approval.value.revoked_unix_seconds == 0);
        REQUIRE(old_approval.value.revoked_by_role == GovernanceRole::Guest);

        DecisionId legacy_auto_id{};
        legacy_auto_id.bytes[15] = 2;
        auto old_auto = legacy.Get(legacy_auto_id);
        REQUIRE(old_auto.Ok());
        REQUIRE(old_auto.value.resolved_by_role == GovernanceRole::Guest);
        REQUIRE(old_auto.value.is_auto_approved);

        DecisionId legacy_override_id{};
        legacy_override_id.bytes[15] = 3;
        auto old_override = legacy.Get(legacy_override_id);
        REQUIRE(old_override.Ok());
        REQUIRE(old_override.value.resolved_by_role == GovernanceRole::Owner);
        legacy.Close();
    }
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(legacy_dir, ec);
    std::cout << "governance_service_smoke_test: OK\n";
    return 0;
}
