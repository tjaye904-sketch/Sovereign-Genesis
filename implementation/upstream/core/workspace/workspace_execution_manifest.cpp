#include "workspace_execution_manifest.hpp"

#include <array>
#include <string>
#include <openssl/evp.h>

namespace sovereign::workspace
{

namespace
{
std::string Sha256Hex(const std::string& value)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &size, EVP_sha256(), nullptr) != 1 || size != 32)
        return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "sha256:";
    result.reserve(71);
    for (unsigned int i = 0; i < size; ++i)
    {
        result.push_back(hex[digest[i] >> 4]);
        result.push_back(hex[digest[i] & 0x0f]);
    }
    return result;
}
} // namespace


const std::vector<WorkspaceResourceProfile>& WorkspaceResourceProfiles()
{
    static const std::vector<WorkspaceResourceProfile> profiles = {
        {"compact", 1, 512, 8192, 64, false},
        {"standard", 2, 1024, 16384, 128, false},
        {"compute", 4, 2048, 32768, 256, false},
        {"isolated", 2, 1536, 16384, 128, false},
        {"accelerated", 4, 3072, 32768, 256, true, 3072},
    };
    return profiles;
}

const std::vector<WorkspaceExecutionManifest>& WorkspaceExecutionManifests()
{
    using Network = WorkspaceNetworkPolicy;
    using Storage = WorkspaceStoragePolicy;
    using Secrets = WorkspaceSecretsPolicy;
    using Model = WorkspaceModelPolicy;
    using Device = WorkspaceDevicePolicy;
    using Package = WorkspacePackagePolicy;
    using Maturity = WorkspaceRuntimeMaturity;

    static std::vector<WorkspaceExecutionManifest> manifests = {
        {"development", "nixos", "26.11", "container", "compute", "code",
         Network::OwnerApprovedAllowlist, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::NixFlakeLockRequired, Maturity::ContractOnly},
        {"knowledge", "debian", "13.8", "container", "compact", "retrieval",
         Network::OwnerApprovedAllowlist, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::AptSnapshotRequired, Maturity::ContractOnly},
        {"business", "ubuntu", "24.04.5", "container", "standard", "general",
         Network::OwnerApprovedAllowlist, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::AptSnapshotRequired, Maturity::ContractOnly},
        {"finance", "nixos", "26.11", "sandbox", "compact", "analysis",
         Network::DenyAll, Storage::SensitivePrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::NixFlakeLockRequired, Maturity::ContractOnly},
        {"life-management", "ubuntu", "24.04.5", "container", "standard", "general",
         Network::DenyAll, Storage::SensitivePrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::AptSnapshotRequired, Maturity::ContractOnly},
        {"health", "fedora", "45", "vm", "isolated", "health_summary",
         Network::DenyAll, Storage::SensitivePrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::DnfSnapshotRequired, Maturity::ContractOnly},
        {"research", "debian", "13.8", "container", "compute", "reasoning",
         Network::OwnerApprovedAllowlist, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::AptSnapshotRequired, Maturity::ContractOnly},
        {"security", "nixos", "26.11", "vm", "isolated", "defensive_analysis",
         Network::IsolatedTargetAllowlist, Storage::SensitivePrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::NixFlakeLockRequired, Maturity::ContractOnly},
        {"infrastructure", "nixos", "26.11", "vm", "compute", "operations",
         Network::FederationControlOnly, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::NixFlakeLockRequired, Maturity::ContractOnly},
        {"automation", "debian", "13.8", "sandbox", "compact", "workflow_planning",
         Network::OwnerApprovedAllowlist, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::AptSnapshotRequired, Maturity::ContractOnly},
        {"robotics", "ubuntu", "24.04.5", "container", "compute", "robotics_simulation",
         Network::DeviceIsolated, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::OwnerApprovedDeviceAllowlist,
         Package::AptSnapshotRequired, Maturity::ContractOnly},
        {"communications", "fedora", "45", "container", "standard", "message_drafting",
         Network::OwnerApprovedAllowlist, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::DnfSnapshotRequired, Maturity::ContractOnly},
        {"creative", "ubuntu", "24.04.5", "container", "accelerated", "multimodal_creation",
         Network::OwnerApprovedAllowlist, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::GpuOptionalOwnerApproved,
         Package::AptSnapshotRequired, Maturity::ContractOnly},
        {"intelligence", "nixos", "26.11", "vm", "accelerated", "model_orchestration",
         Network::DenyAll, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::GpuOptionalOwnerApproved,
         Package::NixFlakeLockRequired, Maturity::ContractOnly},
        {"governance", "debian", "13.8", "sandbox", "standard", "policy_analysis",
         Network::DenyAll, Storage::SensitivePrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::AptSnapshotRequired, Maturity::ContractOnly},
        {"federation", "nixos", "26.11", "container", "standard", "topology_analysis",
         Network::FederationControlOnly, Storage::PrivatePersistent,
         Secrets::NoSecretsByDefault, Model::LocalOnly, Device::None,
         Package::NixFlakeLockRequired, Maturity::ContractOnly},
    };
    // Apply storage requirements that are stricter than the generic defaults.
    static const bool policies_applied = []() {
        for (auto& manifest : manifests)
        {
            manifest.at_rest_encryption_required =
                manifest.storage_policy == Storage::SensitivePrivatePersistent;
        }
        return true;
    }();
    (void)policies_applied;
    return manifests;
}

const WorkspaceExecutionManifest* FindExecutionManifest(const std::string& slug)
{
    for (const auto& manifest : WorkspaceExecutionManifests())
    {
        if (manifest.workspace_slug == slug)
            return &manifest;
    }
    return nullptr;
}

const WorkspaceResourceProfile* FindResourceProfile(const std::string& id)
{
    for (const auto& profile : WorkspaceResourceProfiles())
    {
        if (profile.id == id)
            return &profile;
    }
    return nullptr;
}

std::string ComputeWorkspaceResourceProfileDigest(const WorkspaceResourceProfile& profile)
{
    const std::string canonical =
        "sovereign-workspace-resource-profile-v1\n" + profile.id + "\n" +
        std::to_string(profile.cpu_limit) + "\n" +
        std::to_string(profile.memory_limit_mb) + "\n" +
        std::to_string(profile.persistent_storage_limit_mb) + "\n" +
        std::to_string(profile.process_limit) + "\n" +
        (profile.gpu_optional ? "1" : "0") + "\n" +
        std::to_string(profile.gpu_memory_limit_mb);
    return Sha256Hex(canonical);
}

std::string ComputeWorkspaceExecutionPolicyDigest(const WorkspaceExecutionManifest& manifest)
{
    const std::string canonical =
        "sovereign-workspace-execution-policy-v1\n" +
        manifest.workspace_slug + "\n" + manifest.operating_system + "\n" +
        manifest.os_version + "\n" + manifest.substrate + "\n" +
        manifest.resource_profile_id + "\n" + manifest.model_task_profile + "\n" +
        std::to_string(static_cast<unsigned>(manifest.network_policy)) + "\n" +
        std::to_string(static_cast<unsigned>(manifest.storage_policy)) + "\n" +
        std::to_string(static_cast<unsigned>(manifest.secrets_policy)) + "\n" +
        std::to_string(static_cast<unsigned>(manifest.model_policy)) + "\n" +
        std::to_string(static_cast<unsigned>(manifest.device_policy)) + "\n" +
        std::to_string(static_cast<unsigned>(manifest.package_policy)) + "\n" +
        std::to_string(static_cast<unsigned>(manifest.runtime_maturity)) + "\n" +
        (manifest.network_egress_enabled ? "1" : "0") + "\n" +
        (manifest.runtime_provisioning_enabled ? "1" : "0") + "\n" +
        (manifest.package_versions_pinned ? "1" : "0") + "\n" +
        (manifest.image_digest_pinned ? "1" : "0") + "\n" +
        (manifest.secrets_enabled_by_default ? "1" : "0") + "\n" +
        (manifest.device_access_enabled_by_default ? "1" : "0") + "\n" +
        (manifest.at_rest_encryption_required ? "1" : "0") + "\n" +
        (manifest.workspace_data_mount_required ? "1" : "0") + "\n" +
        (manifest.backup_enabled_by_default ? "1" : "0") + "\n" +
        (manifest.backup_requires_owner_approval ? "1" : "0") + "\n" +
        (manifest.owner_approval_required_for_network ? "1" : "0") + "\n" +
        (manifest.owner_approval_required_for_secrets ? "1" : "0") + "\n" +
        (manifest.owner_approval_required_for_device ? "1" : "0") + "\n" +
        manifest.package_manifest_state + "\n" + manifest.retention_policy + "\n" +
        manifest.backup_policy;
    return Sha256Hex(canonical);
}

} // namespace sovereign::workspace
