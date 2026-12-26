#include "node_registry.hpp"
#include "workspace_blueprints.hpp"
#include "workspace_execution_manifest.hpp"
#include "workspace_function_catalog.hpp"
#include "model_role_catalog.hpp"
#include "workspace_package_inventory.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>

#define REQUIRE(condition) do { \
    if (!(condition)) { \
        std::cerr << "REQUIRE failed: " #condition "\n"; \
        return 1; \
    } \
} while (false)

int main()
{
    namespace fs = std::filesystem;
    namespace node = sovereign::node;
    namespace workspace = sovereign::workspace;
    namespace model_router = sovereign::model_router;

    const auto root = fs::current_path() / "canonical_16_workspace_contract_test_data";
    fs::remove_all(root);

    node::NodeRegistry registry;
    REQUIRE(registry.Open(root) == node::NodeError::Ok);
    REQUIRE(workspace::StagedBlueprintCount() == 16);
    REQUIRE(workspace::StagedBlueprints().size() == 16);

    const auto first_ensure = registry.EnsureSixteenLocalNodes();
    REQUIRE(first_ensure.Ok());
    REQUIRE(first_ensure.value == 16);
    const auto initial_core_metadata = registry.GetCorePromotionMetadata();
    REQUIRE(initial_core_metadata.Ok());
    REQUIRE(initial_core_metadata.value.state == node::CorePromotionState::SingleMachine);
    REQUIRE(initial_core_metadata.value.identity_continuity);
    REQUIRE(initial_core_metadata.value.governance_continuity);
    const auto first_list = registry.List();
    REQUIRE(first_list.Ok());
    REQUIRE(first_list.value.size() == 16);

    std::map<std::string, node::NodeId> first_ids;
    for (const auto& record : first_list.value)
        first_ids.emplace(record.name, record.id);

    const auto knowledge_node = registry.FindByName("local-knowledge");
    REQUIRE(knowledge_node.Ok());
    auto independent_profile =
        registry.GetLocalNodeContract(knowledge_node.value.id);
    REQUIRE(independent_profile.Ok());
    independent_profile.value.operating_system = "alpine";
    independent_profile.value.os_version = "3.22";
    independent_profile.value.substrate = "oci";
    independent_profile.value.profile_path = "profiles/knowledge/alpine";
    independent_profile.value.data_dir = "data/knowledge/private";
    independent_profile.value.tools_profile = "tools/knowledge/alpine";
    independent_profile.value.environment_profile =
        "environments/knowledge/alpine";
    REQUIRE(registry.SetLocalNodeContract(
                knowledge_node.value.id, independent_profile.value).Ok());

    REQUIRE(registry.PrepareWorkspaceMigration(
                "knowledge", "purchased-knowledge-01").Ok());
    auto prepared_migration =
        registry.GetLocalNodeContract(knowledge_node.value.id);
    REQUIRE(prepared_migration.Ok());
    REQUIRE(prepared_migration.value.migration_state ==
            node::WorkspaceMigrationState::Prepared);
    REQUIRE(prepared_migration.value.migration_source == "single-machine");
    REQUIRE(prepared_migration.value.migration_target ==
            "purchased-knowledge-01");
    REQUIRE(prepared_migration.value.storage_identity == "workspace-knowledge");
    REQUIRE(prepared_migration.value.operating_system == "alpine");
    REQUIRE(prepared_migration.value.profile_path ==
            "profiles/knowledge/alpine");
    REQUIRE(registry.PrepareWorkspaceMigration(
                "knowledge", "other-hardware").error ==
            node::NodeError::InvalidArgument);
    REQUIRE(registry.PrepareWorkspaceMigration(
                "knowledge", "purchased-knowledge-01").Ok());
    REQUIRE(registry.CompleteWorkspaceMigration(
                "knowledge", "purchased-knowledge-01").error ==
            node::NodeError::RuntimeUnavailable);
    const auto migration_attempt = registry.ReplaceWorkspaceNode(
        "knowledge", "purchased-knowledge-01", "hardware://worker-01");
    REQUIRE(migration_attempt.error == node::NodeError::RuntimeUnavailable);
    const auto still_local = registry.FindByName("local-knowledge");
    REQUIRE(still_local.Ok());
    REQUIRE(still_local.value.workspace_name == "knowledge");
    REQUIRE(registry.ListByWorkspace("knowledge").value.size() == 1);
    const auto repeat_ensure = registry.EnsureSixteenLocalNodes();
    REQUIRE(repeat_ensure.Ok());
    REQUIRE(repeat_ensure.value == 16);
    prepared_migration =
        registry.GetLocalNodeContract(knowledge_node.value.id);
    REQUIRE(prepared_migration.Ok());
    REQUIRE(prepared_migration.value.migration_state ==
            node::WorkspaceMigrationState::Prepared);
    REQUIRE(registry.CompleteWorkspaceMigration(
                "knowledge", "wrong-target").error ==
            node::NodeError::InvalidArgument);
    REQUIRE(registry.CompleteWorkspaceMigration(
                "knowledge", "purchased-knowledge-01").error ==
            node::NodeError::RuntimeUnavailable);
    REQUIRE(registry.ReplaceWorkspaceNode(
                "knowledge", "other-hardware", "local").error ==
            node::NodeError::InvalidArgument);
    const auto routed_knowledge =
        registry.RouteWorkspaceAction("knowledge", "inspect", "");
    REQUIRE(routed_knowledge.Ok());
    REQUIRE(!routed_knowledge.value.allowed);
    REQUIRE(routed_knowledge.value.reason == "node_unhealthy:unknown");
    REQUIRE(routed_knowledge.value.node_name == "local-knowledge");
    REQUIRE(routed_knowledge.value.workspace_context_identity ==
            "workspace-knowledge");
    const auto routed_research =
        registry.RouteWorkspaceAction("research", "inspect", "");
    REQUIRE(routed_research.Ok());
    REQUIRE(!routed_research.value.allowed);
    REQUIRE(routed_research.value.reason == "node_unhealthy:unknown");
    REQUIRE(routed_research.value.workspace_context_identity ==
            "workspace-research");
    REQUIRE(routed_research.value.node_name !=
            routed_knowledge.value.node_name);
    const auto context_execution =
        registry.ExecuteOnBoundNode("knowledge", "compute", "", "context");
    REQUIRE(context_execution.Ok());
    REQUIRE(!context_execution.value.executed);
    REQUIRE(context_execution.value.reason == "node_unhealthy:unknown");
    REQUIRE(context_execution.value.workspace_context_identity ==
            "workspace-knowledge");

    const auto second_ensure = registry.EnsureSixteenLocalNodes();
    REQUIRE(second_ensure.Ok());
    REQUIRE(second_ensure.value == 16);
    const auto second_list = registry.List();
    REQUIRE(second_list.Ok());
    REQUIRE(second_list.value.size() == 16);
    for (const auto& record : second_list.value)
    {
        if (record.name.rfind("local-", 0) == 0)
            REQUIRE(first_ids.at(record.name) == record.id);
    }

    REQUIRE(workspace::WorkspaceExecutionManifests().size() == 16);
    REQUIRE(workspace::WorkspaceResourceProfiles().size() == 5);
    REQUIRE(model_router::ModelRoleProfiles().size() == 15);
    REQUIRE(workspace::WorkspacePackageInventory().size() == 139);
    REQUIRE(workspace::WorkspaceFunctionContracts().size() == 26);
    const auto* backup_contract = workspace::FindWorkspaceFunctionContract("core-backup");
    REQUIRE(backup_contract != nullptr);
    REQUIRE(backup_contract->owner_secret_required);
    REQUIRE(!backup_contract->owner_session_required);

    std::set<std::string> declared_functions;
    std::set<std::string> profile_paths;
    std::set<std::string> data_dirs;
    std::set<std::string> tool_profiles;
    std::set<std::string> environment_profiles;
    std::set<std::string> operating_systems;
    std::set<std::string> substrates;
    bool has_nixos_2611 = false;
    bool has_non_nixos = false;
    for (const auto& blueprint : workspace::StagedBlueprints())
    {
        const auto bound_nodes = registry.ListByWorkspace(blueprint.slug);
        REQUIRE(bound_nodes.Ok());
        REQUIRE(bound_nodes.value.size() == 1);
        const auto& record = bound_nodes.value.front();
        REQUIRE(record.kind == node::NodeKind::WorkspaceBound);
        REQUIRE(record.workspace_name == blueprint.slug);

        const auto contract = registry.GetLocalNodeContract(record.id);
        REQUIRE(contract.Ok());
        REQUIRE(workspace::IsValidWorkspaceContract(contract.value));
        REQUIRE(contract.value.workspace_slug == blueprint.slug);
        const auto* execution = workspace::FindExecutionManifest(blueprint.slug);
        REQUIRE(execution != nullptr);
        REQUIRE(!execution->operating_system.empty());
        REQUIRE(!execution->os_version.empty());
        REQUIRE(execution->substrate == "container" ||
                execution->substrate == "sandbox" || execution->substrate == "vm");
        REQUIRE(execution->runtime_maturity ==
                workspace::WorkspaceRuntimeMaturity::ContractOnly);
        REQUIRE(!execution->runtime_provisioning_enabled);
        REQUIRE(!execution->network_egress_enabled);
        REQUIRE(!execution->package_versions_pinned);
        REQUIRE(!execution->image_digest_pinned);
        REQUIRE(!execution->secrets_enabled_by_default);
        REQUIRE(!execution->device_access_enabled_by_default);
        REQUIRE(!execution->backup_enabled_by_default);
        REQUIRE(execution->backup_requires_owner_approval);
        REQUIRE(execution->owner_approval_required_for_network);
        REQUIRE(execution->owner_approval_required_for_secrets);
        REQUIRE(execution->owner_approval_required_for_device);
        REQUIRE(execution->package_manifest_state == "names_only_unpinned");
        REQUIRE(execution->retention_policy == "inherit_owner_policy");
        REQUIRE(execution->backup_policy == "owner_approved_local_archive");
        REQUIRE(execution->model_policy == workspace::WorkspaceModelPolicy::LocalOnly);
        const auto* model_role = model_router::FindModelRoleProfile(execution->model_task_profile);
        REQUIRE(model_role != nullptr);
        REQUIRE(!model_role->required_modalities.empty());
        REQUIRE(model_role->minimum_system_ram_mb >= 512);
        REQUIRE(model_role->model_memory_budget_mb >= 512);
        REQUIRE(model_role->context_window_tokens >= 4096);
        REQUIRE(model_role->cpu_fallback_allowed);
        REQUIRE(!model_role->remote_allowed);
        REQUIRE(model_role->artifact_id.empty());
        REQUIRE(model_role->artifact_digest.empty());
        REQUIRE(model_role->artifact_state == "unbound");
        REQUIRE(model_role->gpu_memory_budget_mb <= 3072);
        REQUIRE(blueprint.maturity == "contract_only");
        for (const auto& function : blueprint.functions)
        {
            declared_functions.insert(function);
            const auto* function_contract = workspace::FindWorkspaceFunctionContract(function);
            REQUIRE(function_contract != nullptr);
            REQUIRE(!function_contract->entrypoint.empty());
            REQUIRE(!function_contract->description.empty());
            REQUIRE(!function_contract->capability_requirement.empty());
            REQUIRE(workspace::WorkspaceFunctionStatusName(function_contract->status) !=
                    std::string("unknown"));
            if (function_contract->runtime_provider_required)
                REQUIRE(function_contract->status ==
                        workspace::WorkspaceFunctionStatus::RuntimeUnavailable);
            if (function_contract->owner_decision_required)
                REQUIRE(!function_contract->capability_requirement.empty());
        }
        const auto* resource = workspace::FindResourceProfile(execution->resource_profile_id);
        REQUIRE(resource != nullptr);
        REQUIRE(resource->cpu_limit > 0);
        REQUIRE(resource->memory_limit_mb >= 512);
        REQUIRE(resource->persistent_storage_limit_mb >= 4096);
        REQUIRE(resource->process_limit >= 32);
        REQUIRE(resource->gpu_memory_limit_mb <= 3072);
        if (resource->gpu_optional)
            REQUIRE(resource->gpu_memory_limit_mb == 3072);
        else
            REQUIRE(resource->gpu_memory_limit_mb == 0);
        REQUIRE(execution->at_rest_encryption_required ==
                (execution->storage_policy ==
                 workspace::WorkspaceStoragePolicy::SensitivePrivatePersistent));
        if (execution->operating_system == "nixos")
            REQUIRE(execution->package_policy == workspace::WorkspacePackagePolicy::NixFlakeLockRequired);
        else if (execution->operating_system == "fedora")
            REQUIRE(execution->package_policy == workspace::WorkspacePackagePolicy::DnfSnapshotRequired);
        else
            REQUIRE(execution->package_policy == workspace::WorkspacePackagePolicy::AptSnapshotRequired);
        if (blueprint.slug == "robotics")
            REQUIRE(execution->device_policy == workspace::WorkspaceDevicePolicy::OwnerApprovedDeviceAllowlist);
        else if (blueprint.slug == "creative" || blueprint.slug == "intelligence")
            REQUIRE(execution->device_policy == workspace::WorkspaceDevicePolicy::GpuOptionalOwnerApproved);
        else
            REQUIRE(execution->device_policy == workspace::WorkspaceDevicePolicy::None);
        REQUIRE(contract.value.profile_path.rfind("profiles/" + blueprint.slug, 0) == 0);
        REQUIRE(contract.value.data_dir.rfind("data/" + blueprint.slug, 0) == 0);
        REQUIRE(contract.value.tools_profile.rfind("tools/" + blueprint.slug, 0) == 0);
        REQUIRE(contract.value.environment_profile.rfind(
                    "environments/" + blueprint.slug, 0) == 0);
        REQUIRE(contract.value.profile_path.find("/home") == std::string::npos);
        REQUIRE(contract.value.data_dir.find("/home") == std::string::npos);
        REQUIRE(contract.value.tools_profile.find("/home") == std::string::npos);
        REQUIRE(contract.value.environment_profile.find("/home") == std::string::npos);
        REQUIRE(contract.value.network_none);
        REQUIRE(!contract.value.authority);
        REQUIRE(!contract.value.storage_identity.empty());
        if (blueprint.slug == "knowledge")
        {
            REQUIRE(contract.value.migration_state ==
                    node::WorkspaceMigrationState::Prepared);
            REQUIRE(contract.value.migration_target ==
                    "purchased-knowledge-01");
        }
        else
        {
            REQUIRE(contract.value.migration_state ==
                    node::WorkspaceMigrationState::Local);
            REQUIRE(contract.value.migration_source == "single-machine");
            REQUIRE(contract.value.migration_target.empty());
        }
        REQUIRE(!contract.value.operating_system.empty());
        REQUIRE(!contract.value.os_version.empty());
        REQUIRE(!contract.value.substrate.empty());

        profile_paths.insert(contract.value.profile_path);
        data_dirs.insert(contract.value.data_dir);
        tool_profiles.insert(contract.value.tools_profile);
        environment_profiles.insert(contract.value.environment_profile);
        operating_systems.insert(contract.value.operating_system);
        substrates.insert(contract.value.substrate);
        has_nixos_2611 |= contract.value.operating_system == "nixos" &&
                          contract.value.os_version == "26.11";
        has_non_nixos |= contract.value.operating_system != "nixos";

    }
    REQUIRE(declared_functions.size() == 26);
    std::set<std::string> catalog_function_ids;
    for (const auto& function_contract : workspace::WorkspaceFunctionContracts())
    {
        REQUIRE(catalog_function_ids.insert(function_contract.id).second);
        REQUIRE(declared_functions.count(function_contract.id) == 1);
    }
    REQUIRE(catalog_function_ids == declared_functions);

    std::set<std::string> package_reference_keys;
    std::set<std::string> unique_package_names;
    for (const auto& package : workspace::WorkspacePackageInventory())
    {
        const auto* manifest = workspace::FindExecutionManifest(package.workspace_slug);
        REQUIRE(manifest != nullptr);
        REQUIRE(!package.candidate_name.empty());
        REQUIRE(package.resolution_state == "unresolved_candidate");
        REQUIRE(package.package_version.empty());
        REQUIRE(package.source.empty());
        REQUIRE(package.sha256.empty());
        REQUIRE(package.license.empty());
        REQUIRE(package.sbom_reference.empty());
        REQUIRE(!package.install_enabled);
        REQUIRE(package.owner_approval_required);
        const auto selection = workspace::SelectWorkspacePackageManager(
            manifest->operating_system, manifest->package_policy);
        REQUIRE(selection.IsSupported());
        REQUIRE(package.package_manager == selection.manager);
        REQUIRE(package.package_manager_selection_error == selection.error);
        if (package.risk == workspace::WorkspacePackageRisk::NetworkTool ||
            package.risk == workspace::WorkspacePackageRisk::DualUseSecurityTool)
            REQUIRE(package.network_scope_required);
        if (package.risk == workspace::WorkspacePackageRisk::DeviceUtility)
            REQUIRE(package.device_access_required);
        if (package.risk == workspace::WorkspacePackageRisk::InternalArtifact)
            REQUIRE(package.internal_build_required);
        if (package.risk == workspace::WorkspacePackageRisk::UnfreeLicense)
        {
            REQUIRE(package.candidate_name == "code");
            REQUIRE(package.owner_approval_required);
            REQUIRE(!package.install_enabled);
        }
        if (package.security_workspace_only)
            REQUIRE(package.workspace_slug == "security");
        const auto key = package.workspace_slug + ":" +
            workspace::WorkspacePackageKindName(package.kind) + ":" + package.candidate_name;
        REQUIRE(package_reference_keys.insert(key).second);
        unique_package_names.insert(package.candidate_name);
    }
    REQUIRE(package_reference_keys.size() == 139);
    REQUIRE(unique_package_names.size() == 58);
    for (const auto& blueprint : workspace::StagedBlueprints())
    {
        for (const auto& tool : blueprint.os_tools)
        {
            const auto count = std::count_if(
                workspace::WorkspacePackageInventory().begin(),
                workspace::WorkspacePackageInventory().end(),
                [&](const auto& item) {
                    return item.workspace_slug == blueprint.slug &&
                           item.candidate_name == tool &&
                           item.kind == workspace::WorkspacePackageKind::OsTool;
                });
            REQUIRE(count == 1);
        }
        for (const auto& application : blueprint.applications)
        {
            const auto count = std::count_if(
                workspace::WorkspacePackageInventory().begin(),
                workspace::WorkspacePackageInventory().end(),
                [&](const auto& item) {
                    return item.workspace_slug == blueprint.slug &&
                           item.candidate_name == application &&
                           item.kind == workspace::WorkspacePackageKind::Application;
                });
            REQUIRE(count == 1);
        }
    }
    REQUIRE(profile_paths.size() == 16);
    REQUIRE(data_dirs.size() == 16);
    REQUIRE(tool_profiles.size() == 16);
    REQUIRE(environment_profiles.size() == 16);
    REQUIRE(operating_systems.size() > 1);
    REQUIRE(substrates.size() > 1);
    REQUIRE(has_nixos_2611);
    REQUIRE(has_non_nixos);

    struct AdapterProfile
    {
        const char* profile_name;
        const char* adapter_name;
        node::NodeExecutionAdapter adapter;
    };
    const AdapterProfile adapters[] = {
        {"nixos-host", "nixos_host", node::NodeExecutionAdapter::NixosHost},
        {"nixos-vm", "nixos_vm", node::NodeExecutionAdapter::NixosVM},
    };
    for (const auto& adapter : adapters)
    {
        node::NodeConformanceProfile profile;
        profile.adapter = adapter.adapter;
        profile.name = adapter.profile_name;
        profile.profile_path = "profiles/" + std::string(adapter.profile_name);
        profile.data_dir = "data/" + std::string(adapter.profile_name);
        profile.network_none = true;
        profile.authority = false;
        profile.operating_system = "nixos";
        profile.os_version = "26.11";
        profile.substrate = adapter.adapter == node::NodeExecutionAdapter::NixosHost
            ? "host"
            : "vm";
        profile.tools_profile = "tools/" + std::string(adapter.profile_name);
        profile.environment_profile =
            "environments/" + std::string(adapter.profile_name);
        REQUIRE(std::string(node::Name(profile.adapter)) == adapter.adapter_name);
        REQUIRE(node::IsValidNodeConformanceProfile(profile));
        REQUIRE(profile.profile_path.find("/home") == std::string::npos);
        REQUIRE(profile.data_dir.find("/home") == std::string::npos);

    }

    const auto configured_knowledge =
        registry.GetLocalNodeContract(knowledge_node.value.id);
    REQUIRE(configured_knowledge.Ok());
    REQUIRE(configured_knowledge.value.operating_system == "alpine");
    REQUIRE(configured_knowledge.value.os_version == "3.22");
    REQUIRE(configured_knowledge.value.substrate == "oci");
    REQUIRE(configured_knowledge.value.profile_path == "profiles/knowledge/alpine");
    REQUIRE(configured_knowledge.value.migration_state ==
            node::WorkspaceMigrationState::Prepared);

    auto core_peer = registry.RegisterPeer(
        "dedicated-core-01", "hardware://rack-1/core");
    REQUIRE(core_peer.Ok());
    REQUIRE(!registry.PlanCorePromotion("purchased-knowledge-01").Ok());
    REQUIRE(registry.PlanCorePromotion("dedicated-core-01").Ok());
    REQUIRE(registry.PlanCorePromotion("dedicated-core-01").Ok());
    const auto planned_core = registry.GetCorePromotionMetadata();
    REQUIRE(planned_core.Ok());
    REQUIRE(planned_core.value.state == node::CorePromotionState::PromotionPlanned);
    REQUIRE(planned_core.value.source_location == "single-machine");
    REQUIRE(planned_core.value.target_node == "dedicated-core-01");
    REQUIRE(planned_core.value.continuity_identity == "sovereign-core");
    REQUIRE(planned_core.value.identity_continuity);
    REQUIRE(planned_core.value.governance_continuity);
    REQUIRE(registry.CompleteCorePromotion("wrong-core").error ==
            node::NodeError::InvalidArgument);
    REQUIRE(registry.CompleteCorePromotion("dedicated-core-01").error ==
            node::NodeError::RuntimeUnavailable);
    const auto promoted_core = registry.GetCorePromotionMetadata();
    REQUIRE(promoted_core.Ok());
    REQUIRE(promoted_core.value.state ==
            node::CorePromotionState::PromotionPlanned);
    const auto promoted_record = registry.FindByName("dedicated-core-01");
    REQUIRE(promoted_record.Ok());
    REQUIRE(!promoted_record.value.hosts_federation_core);
    REQUIRE(promoted_record.value.workspace_name.empty());
    REQUIRE(!promoted_record.value.contract.authority);

    registry.Close();
    // Simulate a legacy registry-only promotion receipt from an older build.
    {
        std::ofstream legacy(root / "node" / "core-promotion.dat", std::ios::trunc);
        REQUIRE(static_cast<bool>(legacy));
        legacy << static_cast<int>(node::CorePromotionState::DedicatedFederationNode)
               << "|single-machine|dedicated-core-01|sovereign-core|1|1\\n";
    }
    node::NodeRegistry reopened;
    REQUIRE(reopened.Open(root) == node::NodeError::Ok);
    const auto persisted_nodes = reopened.List();
    REQUIRE(persisted_nodes.Ok());
    REQUIRE(persisted_nodes.value.size() == 17);
    std::size_t persisted_local_nodes = 0;
    for (const auto& persisted_node : persisted_nodes.value)
        if (persisted_node.name.rfind("local-", 0) == 0)
            ++persisted_local_nodes;
    REQUIRE(persisted_local_nodes == 16);
    const auto persisted_knowledge =
        reopened.FindByName("local-knowledge");
    REQUIRE(persisted_knowledge.Ok());
    const auto persisted_profile =
        reopened.GetLocalNodeContract(persisted_knowledge.value.id);
    REQUIRE(persisted_profile.Ok());
    REQUIRE(persisted_profile.value.operating_system == "alpine");
    REQUIRE(persisted_profile.value.os_version == "3.22");
    REQUIRE(persisted_profile.value.profile_path == "profiles/knowledge/alpine");
    REQUIRE(persisted_profile.value.migration_state ==
            node::WorkspaceMigrationState::Prepared);
    REQUIRE(persisted_profile.value.migration_target == "purchased-knowledge-01");
    REQUIRE(persisted_profile.value.storage_identity == "workspace-knowledge");
    const auto persisted_core = reopened.GetCorePromotionMetadata();
    REQUIRE(persisted_core.Ok());
    REQUIRE(persisted_core.value.state ==
            node::CorePromotionState::PromotionPlanned);
    REQUIRE(persisted_core.value.target_node == "dedicated-core-01");
    const auto persisted_core_node = reopened.FindByName("dedicated-core-01");
    REQUIRE(persisted_core_node.Ok());
    REQUIRE(!persisted_core_node.value.hosts_federation_core);
    reopened.Close();
    fs::remove_all(root);
    std::cout << "canonical_16_workspace_contract_smoke_test: OK (L76.4)\n";
    return 0;
}
