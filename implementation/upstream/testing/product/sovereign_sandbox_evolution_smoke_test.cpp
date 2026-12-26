#include "sovereign_host.hpp"
#include "test_require.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>

int main()
{
    const auto root = std::filesystem::temp_directory_path() / "sov_sandbox_host_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    sovereign::product::HostConfig cfg;
    cfg.data_root = root;
    sovereign::product::SovereignHost host(cfg);
    REQUIRE(host.Open());

    auto proposal = host.SandboxEvolution().CreateProposal(2);
    REQUIRE(!proposal.id.empty());
    REQUIRE(proposal.status == sovereign::cognitive::SandboxProposalStatus::Isolated);
    REQUIRE(std::filesystem::exists(proposal.sandbox_root));
    REQUIRE(host.SandboxEvolution().ValidateProposal(proposal));
    REQUIRE(host.SandboxEvolution().ApproveProposal(proposal.id, "human"));

    host.Close();
    std::filesystem::remove_all(root, ec);

    // A non-repository working directory must fail closed instead of being
    // recursively copied as though it were the Sovereign source tree.
    const auto invalid_root = std::filesystem::temp_directory_path() / "sov_sandbox_invalid_source";
    std::filesystem::remove_all(invalid_root, ec);
    const auto original_cwd = std::filesystem::current_path();
    const char* source_env = std::getenv("SOVEREIGN_SOURCE_ROOT");
    REQUIRE(source_env != nullptr && source_env[0] != '\0');
    std::filesystem::current_path(source_env);
    cfg.data_root = invalid_root / "data";
    cfg.source_root = invalid_root / "not-a-repository";
    sovereign::product::SovereignHost invalid_host(cfg);
    REQUIRE(invalid_host.Open());
    const auto unavailable = invalid_host.SandboxEvolution().CreateProposal(2);
    REQUIRE(unavailable.id.empty());
    REQUIRE(unavailable.title == "Evolution source unavailable");
    REQUIRE(invalid_host.Evolution().ScanSystem({}, 2).empty());
    invalid_host.Close();
    std::filesystem::current_path(original_cwd);
    std::filesystem::remove_all(invalid_root, ec);
    std::cout << "sovereign_sandbox_evolution_smoke_test: OK\n";
    return 0;
}
