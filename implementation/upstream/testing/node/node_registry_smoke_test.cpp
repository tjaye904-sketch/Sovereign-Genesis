#include "node_registry.hpp"
#include "workspace_blueprints.hpp"
#include <filesystem>
#include <iostream>
#define REQUIRE(c) do { if (!(c)) { std::cerr << "REQUIRE failed: " #c "\n"; return 1; } } while (0)

namespace
{
int FailRandomBytes(unsigned char*, int)
{
    return 0;
}
}

int main()
{
    namespace fs = std::filesystem;
    auto root = fs::temp_directory_path() / "sov-node-reg";
    fs::remove_all(root);

    auto failed_root = root / "entropy-failure";
    sovereign::node::NodeRegistry failed_registry(&FailRandomBytes);
    REQUIRE(failed_registry.Open(failed_root) == sovereign::node::NodeError::Ok);
    REQUIRE(failed_registry.RegisterLocal("local").error ==
            sovereign::node::NodeError::EntropyUnavailable);
    REQUIRE(failed_registry.RegisterPeer("peer", "127.0.0.1:9000").error ==
            sovereign::node::NodeError::EntropyUnavailable);
    REQUIRE(failed_registry.RegisterCandidate("candidate", "127.0.0.1:9001").error ==
            sovereign::node::NodeError::EntropyUnavailable);
    const auto failed_nodes = failed_registry.List();
    REQUIRE(failed_nodes.Ok() && failed_nodes.value.empty());
    failed_registry.Close();

    sovereign::node::NodeRegistry reg;
    REQUIRE(reg.Open(root) == sovereign::node::NodeError::Ok);

    // L2.1
    auto local = reg.RegisterLocal("laptop");
    REQUIRE(local.Ok());
    REQUIRE(reg.Get(local.value).value.health == sovereign::node::NodeHealth::Unknown);
    auto peer = reg.RegisterPeer("edge-1", "10.0.0.2:9000");
    REQUIRE(peer.Ok());
    REQUIRE(reg.List().value.size() == 2);

    // L2.2
    REQUIRE(reg.Heartbeat(local.value, sovereign::node::NodeHealth::Healthy).error ==
            sovereign::node::NodeError::RuntimeUnavailable);
    REQUIRE(reg.Get(local.value).value.health == sovereign::node::NodeHealth::Unknown);
    REQUIRE(reg.Get(local.value).value.last_heartbeat_unix == 0);

    // L2.3
    REQUIRE(sovereign::workspace::StagedBlueprintCount() == 16);
    REQUIRE(reg.BindWorkspace(local.value, "unknown-workspace").error ==
            sovereign::node::NodeError::InvalidArgument);
    REQUIRE(reg.BindWorkspace(local.value, "development").Ok());
    REQUIRE(reg.ListByWorkspace("development").value.size() == 1);
    REQUIRE(reg.BindWorkspace(local.value, "research").error ==
            sovereign::node::NodeError::InvalidArgument);
    REQUIRE(reg.ListByWorkspace("research").value.empty());

    // L76.1: NixOS host and VM execution share one constrained conformance contract.
    REQUIRE(std::string(sovereign::node::Name(
                sovereign::node::NodeExecutionAdapter::NixosHost)) == "nixos_host");
    REQUIRE(std::string(sovereign::node::Name(
                sovereign::node::NodeExecutionAdapter::NixosVM)) == "nixos_vm");
    sovereign::node::NodeConformanceProfile profile;
    profile.adapter = sovereign::node::NodeExecutionAdapter::NixosHost;
    profile.name = "nixos-host";
    profile.profile_path = "profiles/development";
    profile.data_dir = "data/development";
    profile.operating_system = "nixos";
    profile.os_version = "24.11";
    profile.substrate = "host";
    profile.tools_profile = "tools/development";
    profile.environment_profile = "environments/development";
    REQUIRE(sovereign::node::IsValidNodeConformanceProfile(profile));
    profile.adapter = sovereign::node::NodeExecutionAdapter::NixosVM;
    profile.name = "nixos-vm";
    profile.substrate = "vm";
    REQUIRE(sovereign::node::IsValidNodeConformanceProfile(profile));
    auto network_profile = profile;
    network_profile.network_none = false;
    REQUIRE(!sovereign::node::IsValidNodeConformanceProfile(network_profile));
    auto authority_profile = profile;
    authority_profile.authority = true;
    REQUIRE(!sovereign::node::IsValidNodeConformanceProfile(authority_profile));
    auto unknown_adapter_profile = profile;
    unknown_adapter_profile.adapter = static_cast<sovereign::node::NodeExecutionAdapter>(255);
    REQUIRE(!sovereign::node::IsValidNodeConformanceProfile(unknown_adapter_profile));
    auto host_path_profile = profile;
    host_path_profile.profile_path = "/home/user/profiles/development";
    REQUIRE(!sovereign::node::IsValidNodeConformanceProfile(host_path_profile));

    // L67: local compute is workspace-bound, isolated, and never an authority.
    sovereign::node::LocalNodeContract contract;
    contract.kind = sovereign::node::LocalNodeKind::Container;
    contract.workspace_slug = "development";
    contract.profile_path = "profiles/development";
    contract.data_dir = "data/development";
    contract.network_none = true;
    contract.authority = false;
    contract.operating_system = "nixos";
    contract.os_version = "24.11";
    contract.substrate = "container";
    contract.tools_profile = "tools/development";
    contract.environment_profile = "environments/development";
    contract.migration_source = "single-machine";
    contract.storage_identity = "workspace-development";
    REQUIRE(sovereign::workspace::IsValidWorkspaceContract(contract));
    REQUIRE(reg.SetLocalNodeContract(local.value, contract).Ok());

    auto authority_contract = contract;
    authority_contract.authority = true;
    REQUIRE(!sovereign::workspace::IsValidWorkspaceContract(authority_contract));
    REQUIRE(reg.SetLocalNodeContract(local.value, authority_contract).error ==
            sovereign::node::NodeError::InvalidArgument);

    auto network_contract = contract;
    network_contract.network_none = false;
    REQUIRE(!sovereign::workspace::IsValidWorkspaceContract(network_contract));
    REQUIRE(reg.SetLocalNodeContract(local.value, network_contract).error ==
            sovereign::node::NodeError::InvalidArgument);

    auto host_path_contract = contract;
    host_path_contract.data_dir = "/home/user/data/development";
    REQUIRE(!sovereign::workspace::IsValidWorkspaceContract(host_path_contract));
    REQUIRE(reg.SetLocalNodeContract(local.value, host_path_contract).error ==
            sovereign::node::NodeError::InvalidArgument);
    auto cross_workspace_contract = contract;
    cross_workspace_contract.workspace_slug = "research";
    REQUIRE(reg.SetLocalNodeContract(local.value, cross_workspace_contract).error ==
            sovereign::node::NodeError::InvalidArgument);

    // L2.4
    REQUIRE(reg.SetCapabilities(local.value, {"host.cli", "model.chat"}).Ok());
    REQUIRE(reg.NodeHasCapability(local.value, "host.cli").value == true);
    REQUIRE(reg.NodeHasCapability(local.value, "voice.speak").value == false);

    // L2.5
    REQUIRE(reg.AppendEvent("test", "ok").Ok());
    REQUIRE(reg.RecentEvents(5).value.size() >= 1);
    // L11: workspace plan routing
    auto r_ok = reg.RouteWorkspaceAction("development", "cli", "host.cli");
    REQUIRE(r_ok.Ok() && !r_ok.value.allowed && r_ok.value.node_name == "laptop");
    REQUIRE(r_ok.value.reason == "node_unhealthy:unknown");
    REQUIRE(r_ok.value.workspace_context_identity == "workspace-development");
    auto r_nocap = reg.RouteWorkspaceAction("development", "speak", "voice.speak");
    REQUIRE(r_nocap.Ok() && !r_nocap.value.allowed &&
            r_nocap.value.reason == "node_unhealthy:unknown");
    auto r_unb = reg.RouteWorkspaceAction("research", "cli", "host.cli");
    REQUIRE(r_unb.Ok() && !r_unb.value.allowed && r_unb.value.reason == "no_node_bound_to_workspace");
    // L12: governed execution on bound node
    auto ex_ok = reg.ExecuteOnBoundNode("development", "cli", "host.cli", "echo ok");
    REQUIRE(ex_ok.Ok() && !ex_ok.value.executed && !ex_ok.value.node_id_hex.empty());
    REQUIRE(ex_ok.value.reason == "node_unhealthy:unknown");
    REQUIRE(ex_ok.value.output.empty());
    REQUIRE(ex_ok.value.workspace_context_identity == "workspace-development");
    auto ex_deny = reg.ExecuteOnBoundNode("research", "cli", "host.cli", "echo fail");
    REQUIRE(ex_deny.Ok() && !ex_deny.value.executed && ex_deny.value.reason == "no_node_bound_to_workspace");

    reg.Close();
    sovereign::node::NodeRegistry reg2;
    REQUIRE(reg2.Open(root) == sovereign::node::NodeError::Ok);
    REQUIRE(reg2.FindByName("laptop").Ok());
    const auto persisted_contract = reg2.GetLocalNodeContract(local.value);
    REQUIRE(persisted_contract.Ok());
    REQUIRE(persisted_contract.value.kind == sovereign::node::LocalNodeKind::Container);
    REQUIRE(persisted_contract.value.workspace_slug == "development");
    REQUIRE(persisted_contract.value.profile_path == "profiles/development");
    REQUIRE(persisted_contract.value.data_dir == "data/development");
    REQUIRE(persisted_contract.value.operating_system == "nixos");
    REQUIRE(persisted_contract.value.os_version == "24.11");
    REQUIRE(persisted_contract.value.substrate == "container");
    REQUIRE(persisted_contract.value.tools_profile == "tools/development");
    REQUIRE(persisted_contract.value.environment_profile == "environments/development");
    REQUIRE(persisted_contract.value.migration_state ==
            sovereign::node::WorkspaceMigrationState::Local);
    REQUIRE(persisted_contract.value.migration_source == "single-machine");
    REQUIRE(persisted_contract.value.storage_identity == "workspace-development");
    REQUIRE(persisted_contract.value.network_none);
    REQUIRE(!persisted_contract.value.authority);

    REQUIRE(reg2.PrepareWorkspaceMigration("development", "remote-target").Ok());
    REQUIRE(reg2.CompleteWorkspaceMigration("development", "remote-target").error ==
            sovereign::node::NodeError::RuntimeUnavailable);
    REQUIRE(reg2.ReplaceWorkspaceNode("development", "remote-target", "local").error ==
            sovereign::node::NodeError::RuntimeUnavailable);

    const auto ensured = reg2.EnsureSixteenLocalNodes();
    REQUIRE(ensured.Ok() && ensured.value == 16);
    for (const auto& record : reg2.List().value) {
        if (record.name.rfind("local-", 0) == 0) {
            REQUIRE(record.health == sovereign::node::NodeHealth::Unknown);
            REQUIRE(record.last_heartbeat_unix == 0);
        }
    }

    fs::remove_all(root);
    std::cout << "node_registry_smoke_test: OK (L2.1-L2.5, L67)\n";
    return 0;
}
