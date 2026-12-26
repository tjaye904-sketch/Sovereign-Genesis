#include "evolution_engine.hpp"
#include "test_require.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

int main()
{
    using namespace sovereign::cognitive;

    const char* source_root = std::getenv("SOVEREIGN_TEST_SOURCE_ROOT");
    REQUIRE(source_root != nullptr);
    const auto repo_root = std::filesystem::path(source_root);
    const auto sandbox_root = repo_root / "build" / "cognitive_evolution_sandbox_test";
    const auto source_cmake = repo_root / "CMakeLists.txt";
    std::ifstream source_before_file(source_cmake, std::ios::binary);
    REQUIRE(source_before_file.good());
    const std::string source_before{
        std::istreambuf_iterator<char>(source_before_file),
        std::istreambuf_iterator<char>()};
    std::error_code ec;
    std::filesystem::remove_all(sandbox_root, ec);

    SandboxedEvolutionEngine sandbox(repo_root, sandbox_root);
    auto proposal = sandbox.CreateProposal(2);
    REQUIRE(!proposal.id.empty());
    REQUIRE(proposal.status == SandboxProposalStatus::Isolated);
    REQUIRE(std::filesystem::exists(proposal.sandbox_root));
    REQUIRE(std::filesystem::exists(proposal.sandbox_root / "CMakeLists.txt"));
    REQUIRE(!std::filesystem::equivalent(proposal.source_root, proposal.sandbox_root));

    const bool validated = sandbox.ValidateProposal(proposal);
    REQUIRE(validated);
    REQUIRE(!proposal.validation_log.empty());
    REQUIRE(!proposal.rollback_command.empty());
    REQUIRE(proposal.rollback_summary.find("sandbox") != std::string::npos ||
            proposal.rollback_summary.find("source") != std::string::npos);

    auto lifecycle = sandbox.PendingProposals();
    REQUIRE(lifecycle.size() == 1);
    REQUIRE(lifecycle.front().status == SandboxProposalStatus::ValidationPassed);
    REQUIRE(lifecycle.front().requires_human_approval);
    REQUIRE(!sandbox.ApplyApprovedProposal(proposal.id));
    REQUIRE(sandbox.ApproveProposal(proposal.id, "human"));

    lifecycle = sandbox.PendingProposals();
    REQUIRE(lifecycle.size() == 1);
    REQUIRE(lifecycle.front().status == SandboxProposalStatus::Approved);
    REQUIRE(!lifecycle.front().requires_human_approval);
    REQUIRE(sandbox.ApplyApprovedProposal(proposal.id));

    lifecycle = sandbox.PendingProposals();
    REQUIRE(lifecycle.empty());
    const auto rollback_records = sandbox.GetRollbackRecords();
    REQUIRE(rollback_records.size() == 1);
    REQUIRE(rollback_records.front().proposal_id == proposal.id);
    REQUIRE(rollback_records.front().source_root == repo_root);
    REQUIRE(rollback_records.front().sandbox_root == proposal.sandbox_root);
    REQUIRE(rollback_records.front().summary.find("source was not modified") != std::string::npos);

    std::ifstream source_after_file(source_cmake, std::ios::binary);
    REQUIRE(source_after_file.good());
    const std::string source_after{
        std::istreambuf_iterator<char>(source_after_file),
        std::istreambuf_iterator<char>()};
    REQUIRE(source_after == source_before);

    std::filesystem::remove_all(sandbox_root, ec);
    std::cout << "cognitive_evolution_sandbox_smoke_test: OK\n";
    return 0;
}
