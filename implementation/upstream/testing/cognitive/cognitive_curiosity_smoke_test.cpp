#include "curiosity_engine.hpp"
#include "test_require.hpp"
#include <filesystem>
#include <iostream>

int main()
{
    using namespace sovereign::cognitive;

    CuriosityEngine curiosity(nullptr);
    PrincipalId user{};
    user.bytes[0] = 7;

    auto proposal = curiosity.Propose(user, "battery performance", {});
    REQUIRE(proposal.Ok());
    REQUIRE(proposal.value.topic == "battery performance");
    REQUIRE(proposal.value.questions.size() >= 2);
    REQUIRE(proposal.value.questions[0].find("battery") != std::string::npos ||
            proposal.value.questions[0].find("performance") != std::string::npos);

    curiosity.QueueDiscovery("battery performance", 0.9);
    auto queue = curiosity.DiscoveryQueueSnapshot();
    REQUIRE(!queue.empty());
    REQUIRE(queue.front().topic == "battery performance");

    curiosity.ObserveInterest("battery performance", 1.5);
    auto graph = curiosity.InterestGraph(5);
    REQUIRE(!graph.empty());
    REQUIRE(graph.front().topic == "battery performance");

    const auto state_directory =
        std::filesystem::current_path() / "curiosity_investigation_smoke";
    std::filesystem::remove_all(state_directory);

    sovereign::memory::MemoryEngine investigation_memory;
    REQUIRE(investigation_memory.Open(state_directory / "memory") ==
            sovereign::memory::MemoryError::Ok);
    CuriosityEngine persisted(&investigation_memory);
    REQUIRE(persisted.Open(state_directory));
    persisted.ObserveInterest("solar storage", 1.0);
    const auto investigation = persisted.ProposeNextInvestigation();
    REQUIRE(investigation.Ok());
    REQUIRE(investigation.value.topic == "solar storage");
    REQUIRE(investigation.value.questions.size() == 3);
    REQUIRE(persisted.ApproveInvestigation(
                investigation.value.id, "", "governance-decision-1")
                .error == CognitiveError::InvalidArgument);
    REQUIRE(persisted.ApproveInvestigation(
                investigation.value.id, "reviewer", "")
                .error == CognitiveError::GovernanceRequired);
    REQUIRE(persisted.ApproveInvestigation(
                investigation.value.id, "reviewer", "governance-decision-1")
                .Ok());
    const auto reintegrated = persisted.ReintegrateFindings(
        investigation.value.id, "Storage performance improved.");
    REQUIRE(reintegrated.Ok());
    REQUIRE(reintegrated.value.status == CuriosityInvestigationStatus::Reintegrated);
    const auto findings = investigation_memory.ListByTag("investigation");
    REQUIRE(findings.Ok());
    REQUIRE(findings.value.size() == 1);
    REQUIRE(findings.value.front().body.find("Storage performance improved.") != std::string::npos);
    const auto updated_graph = persisted.InterestGraph(5);
    REQUIRE(!updated_graph.empty());
    REQUIRE(updated_graph.front().topic == "solar storage");
    REQUIRE(updated_graph.front().mentions >= 2);

    const auto declined = persisted.ProposeNextInvestigation();
    REQUIRE(declined.Ok());
    REQUIRE(persisted.RejectInvestigation(
                declined.value.id, "reviewer", "governance-decision-2")
                .Ok());

    persisted.ObserveInterest("battery telemetry", 1.0);
    persisted.ObserveInterest("grid balancing", 1.0);
    persisted.ObserveInterest("thermal storage", 1.0);
    persisted.ObserveInterest("wind generation", 1.0);
    const auto active_one = persisted.ProposeNextInvestigation();
    const auto active_two = persisted.ProposeNextInvestigation();
    const auto active_three = persisted.ProposeNextInvestigation();
    REQUIRE(active_one.Ok());
    REQUIRE(active_two.Ok());
    REQUIRE(active_three.Ok());
    REQUIRE(persisted.ProposeNextInvestigation().error == CognitiveError::InvalidArgument);
    REQUIRE(persisted.Close());
    investigation_memory.Close();

    CuriosityEngine reloaded(nullptr);
    REQUIRE(reloaded.Open(state_directory));
    const auto sessions = reloaded.InvestigationSessions();
    REQUIRE(sessions.size() == 5);
    REQUIRE(sessions.front().topic == "solar storage");
    REQUIRE(sessions.front().findings == "Storage performance improved.");
    REQUIRE(sessions.front().reviewed_by == "reviewer");
    REQUIRE(sessions.front().governance_decision_id == "governance-decision-1");
    REQUIRE(sessions.front().status == CuriosityInvestigationStatus::Reintegrated);
    REQUIRE(sessions[1].status == CuriosityInvestigationStatus::Rejected);
    REQUIRE(sessions[1].reviewed_by == "reviewer");
    REQUIRE(sessions[1].governance_decision_id == "governance-decision-2");
    REQUIRE(sessions[2].status == CuriosityInvestigationStatus::Proposed);
    REQUIRE(sessions[3].status == CuriosityInvestigationStatus::Proposed);
    REQUIRE(sessions[4].status == CuriosityInvestigationStatus::Proposed);
    REQUIRE(reloaded.Close());
    std::filesystem::remove_all(state_directory);

    std::cout << "cognitive_curiosity_smoke_test: OK\n";
    return 0;
}
