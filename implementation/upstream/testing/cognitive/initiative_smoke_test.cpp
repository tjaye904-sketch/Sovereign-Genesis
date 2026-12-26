#include "initiative.hpp"
#include "test_require.hpp"

#include <ctime>
#include <filesystem>
#include <iostream>

namespace
{
std::uint64_t LocalTimestamp(int hour, int minute)
{
    const std::time_t current_time = std::time(nullptr);
    std::tm local_time{};
    if (localtime_r(&current_time, &local_time) == nullptr)
    {
        return 0;
    }
    local_time.tm_hour = hour;
    local_time.tm_min = minute;
    local_time.tm_sec = 0;
    local_time.tm_isdst = -1;
    const std::time_t timestamp = std::mktime(&local_time);
    return timestamp < 0 ? 0 : static_cast<std::uint64_t>(timestamp);
}
} // namespace

int main()
{
    using namespace sovereign::cognitive;

    const auto directory =
        std::filesystem::current_path() / "initiative-governance-test-data";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);

    PrincipalId owner{};
    owner.bytes[0] = 1;
    InitiativeManager manager;
    InitiativeLimits limits;
    limits.hourly_limit = 2;
    limits.quiet_hours = QuietHours{12, 0, 13, 0};
    REQUIRE(manager.Configure(limits));
    REQUIRE(manager.Open(directory));

    const auto quiet_time = LocalTimestamp(12, 30);
    REQUIRE(quiet_time != 0);
    REQUIRE(manager.SubmitProposal(
                owner, "Quiet-hours proposal", "sha256:quiet", quiet_time)
                .error == InitiativeError::QuietHours);

    limits.quiet_hours = QuietHours{};
    REQUIRE(manager.Configure(limits));
    const auto proposal_time = LocalTimestamp(14, 0);
    REQUIRE(proposal_time != 0);
    REQUIRE(manager.SubmitProposal(owner, "Proposal without evidence", "", proposal_time)
                .error == InitiativeError::InvalidArgument);

    const auto accepted = manager.SubmitProposal(
        owner, "Governed proposal", "sha256:abc123", proposal_time);
    REQUIRE(accepted.Ok());
    REQUIRE(accepted.value.status == ProposalStatus::Proposed);
    REQUIRE(!accepted.value.approved);
    REQUIRE(accepted.value.evidence_hash == "sha256:abc123");
    REQUIRE(accepted.value.evidence_gate == "explicit_governance");

    const auto rejected = manager.SubmitProposal(
        owner, "Rejected proposal", "sha256:def456", proposal_time + 60);
    REQUIRE(rejected.Ok());
    REQUIRE(rejected.value.status == ProposalStatus::Proposed);
    REQUIRE(!rejected.value.approved);
    REQUIRE(manager.SubmitProposal(
                owner, "Hourly limit proposal", "sha256:rate-limit", proposal_time + 120)
                .error == InitiativeError::RateLimited);

    REQUIRE(manager.MarkProposal(accepted.value.id, ProposalStatus::Accepted));
    REQUIRE(manager.MarkProposal(rejected.value.id, ProposalStatus::Rejected));
    const auto proposals = manager.List();
    REQUIRE(proposals.size() == 2);
    REQUIRE(proposals[0].status == ProposalStatus::Accepted);
    REQUIRE(proposals[0].approved);
    REQUIRE(proposals[1].status == ProposalStatus::Rejected);
    REQUIRE(!proposals[1].approved);
    REQUIRE(!manager.MarkProposal(rejected.value.id, ProposalStatus::Accepted));
    REQUIRE(manager.Close());

    InitiativeManager reopened;
    REQUIRE(reopened.Open(directory));
    const auto persisted = reopened.List();
    REQUIRE(persisted.size() == 2);
    REQUIRE(persisted[0].evidence_hash == "sha256:abc123");
    REQUIRE(persisted[0].evidence_gate == "explicit_governance");
    REQUIRE(persisted[0].approved);
    REQUIRE(persisted[0].status == ProposalStatus::Accepted);
    REQUIRE(!persisted[1].approved);
    REQUIRE(persisted[1].status == ProposalStatus::Rejected);
    REQUIRE(reopened.Close());
    std::filesystem::remove_all(directory, ec);

    std::cout << "initiative_smoke_test: OK\n";
    return 0;
}
