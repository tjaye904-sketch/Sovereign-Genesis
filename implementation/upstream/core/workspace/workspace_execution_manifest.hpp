#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sovereign::workspace
{

enum class WorkspaceNetworkPolicy
{
    DenyAll,
    OwnerApprovedAllowlist,
    IsolatedTargetAllowlist,
    FederationControlOnly,
    DeviceIsolated
};

enum class WorkspaceStoragePolicy
{
    PrivatePersistent,
    SensitivePrivatePersistent
};

enum class WorkspaceSecretsPolicy
{
    NoSecretsByDefault,
    EphemeralOwnerApproved
};

enum class WorkspaceModelPolicy
{
    LocalOnly,
    LocalPreferredRemoteOwnerApproval
};

enum class WorkspaceDevicePolicy
{
    None,
    OwnerApprovedDeviceAllowlist,
    GpuOptionalOwnerApproved
};

enum class WorkspacePackagePolicy
{
    NixFlakeLockRequired,
    AptSnapshotRequired,
    DnfSnapshotRequired
};

enum class WorkspaceRuntimeMaturity
{
    ContractOnly,
    Development,
    Qualified,
    Production
};

struct WorkspaceResourceProfile
{
    std::string id;
    std::uint16_t cpu_limit{1};
    std::uint32_t memory_limit_mb{512};
    std::uint32_t persistent_storage_limit_mb{8192};
    std::uint16_t process_limit{64};
    bool gpu_optional{false};
    std::uint32_t gpu_memory_limit_mb{0};
};

struct WorkspaceExecutionManifest
{
    std::string workspace_slug;
    std::string operating_system;
    std::string os_version;
    std::string substrate;
    std::string resource_profile_id;
    std::string model_task_profile;

    WorkspaceNetworkPolicy network_policy{WorkspaceNetworkPolicy::DenyAll};
    WorkspaceStoragePolicy storage_policy{WorkspaceStoragePolicy::PrivatePersistent};
    WorkspaceSecretsPolicy secrets_policy{WorkspaceSecretsPolicy::NoSecretsByDefault};
    WorkspaceModelPolicy model_policy{WorkspaceModelPolicy::LocalOnly};
    WorkspaceDevicePolicy device_policy{WorkspaceDevicePolicy::None};
    WorkspacePackagePolicy package_policy{WorkspacePackagePolicy::NixFlakeLockRequired};
    WorkspaceRuntimeMaturity runtime_maturity{WorkspaceRuntimeMaturity::ContractOnly};

    // These are desired policy defaults, not proof of enforcement.
    bool network_egress_enabled{false};
    bool runtime_provisioning_enabled{false};
    bool package_versions_pinned{false};
    bool image_digest_pinned{false};
    bool secrets_enabled_by_default{false};
    bool device_access_enabled_by_default{false};
    bool at_rest_encryption_required{false};
    bool backup_enabled_by_default{false};
    bool backup_requires_owner_approval{true};
    bool owner_approval_required_for_network{true};
    bool owner_approval_required_for_secrets{true};
    bool owner_approval_required_for_device{true};

    // The current package list is a name-only catalog until exact versions,
    // sources, hashes, and licenses are pinned for the selected guest OS.
    std::string package_manifest_state{"names_only_unpinned"};
    std::string retention_policy{"inherit_owner_policy"};
    std::string backup_policy{"owner_approved_local_archive"};
    bool workspace_data_mount_required{false};
};

const std::vector<WorkspaceResourceProfile>& WorkspaceResourceProfiles();
const std::vector<WorkspaceExecutionManifest>& WorkspaceExecutionManifests();
const WorkspaceExecutionManifest* FindExecutionManifest(const std::string& slug);
const WorkspaceResourceProfile* FindResourceProfile(const std::string& id);
std::string ComputeWorkspaceResourceProfileDigest(const WorkspaceResourceProfile& profile);
std::string ComputeWorkspaceExecutionPolicyDigest(const WorkspaceExecutionManifest& manifest);

} // namespace sovereign::workspace
