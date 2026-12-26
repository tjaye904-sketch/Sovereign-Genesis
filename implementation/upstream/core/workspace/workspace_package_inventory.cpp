#include "workspace_package_inventory.hpp"

#include "workspace_blueprints.hpp"
#include "workspace_execution_manifest.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace sovereign::workspace
{
namespace
{

std::string Lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

WorkspacePackageRisk ClassifyRisk(const std::string& name)
{
    const auto value = Lower(name);
    if (value == "aircrack-ng" || value == "ghidra" || value == "hashcat" ||
        value == "john" || value == "metasploit" || value == "sqlmap")
        return WorkspacePackageRisk::DualUseSecurityTool;
    if (value == "avahi-browse" || value == "can-utils" || value == "curl" ||
        value == "iproute2" || value == "nmap" || value == "openssh" ||
        value == "tcpdump" || value == "wireshark" || value == "wireguard-tools")
        return WorkspacePackageRisk::NetworkTool;
    if (value == "i2c-tools" || value == "minicom" || value == "nvidia-smi" ||
        value == "usbutils")
        return WorkspacePackageRisk::DeviceUtility;
    if (value == "code")
        return WorkspacePackageRisk::UnfreeLicense;
    if (value.rfind("sovereign-", 0) == 0 || value == "repoman")
        return WorkspacePackageRisk::InternalArtifact;
    return WorkspacePackageRisk::Standard;
}

void AppendCandidate(std::vector<WorkspacePackageCandidate>& out,
                     const WorkspaceBlueprint& blueprint,
                     const std::string& name,
                     WorkspacePackageKind kind)
{
    const auto* manifest = FindExecutionManifest(blueprint.slug);
    if (manifest == nullptr)
        return;

    const auto risk = ClassifyRisk(name);
    const auto selection = SelectWorkspacePackageManager(
        manifest->operating_system, manifest->package_policy);

    WorkspacePackageCandidate candidate{};
    candidate.workspace_slug = blueprint.slug;
    candidate.candidate_name = name;
    candidate.kind = kind;
    candidate.package_manager = selection.manager;
    candidate.package_manager_selection_error = selection.error;
    candidate.risk = risk;
    if (!selection.IsSupported())
        candidate.resolution_state = "unsupported_operating_system";
    candidate.network_scope_required =
        risk == WorkspacePackageRisk::NetworkTool ||
        risk == WorkspacePackageRisk::DualUseSecurityTool;
    candidate.device_access_required = risk == WorkspacePackageRisk::DeviceUtility;
    candidate.security_workspace_only = risk == WorkspacePackageRisk::DualUseSecurityTool;
    candidate.internal_build_required = risk == WorkspacePackageRisk::InternalArtifact;
    out.push_back(std::move(candidate));
}

} // namespace

WorkspacePackageManagerSelection SelectWorkspacePackageManager(
    const std::string& operating_system,
    WorkspacePackagePolicy package_policy)
{
    if (operating_system.empty())
        return {WorkspacePackageManager::Unsupported,
                WorkspacePackageManagerSelectionError::MissingOperatingSystem};

    if (operating_system == "nixos")
    {
        if (package_policy != WorkspacePackagePolicy::NixFlakeLockRequired)
            return {WorkspacePackageManager::Unsupported,
                    WorkspacePackageManagerSelectionError::PackagePolicyMismatch};
        return {WorkspacePackageManager::Nix, WorkspacePackageManagerSelectionError::None};
    }

    if (operating_system == "debian" || operating_system == "ubuntu")
    {
        if (package_policy != WorkspacePackagePolicy::AptSnapshotRequired)
            return {WorkspacePackageManager::Unsupported,
                    WorkspacePackageManagerSelectionError::PackagePolicyMismatch};
        return {WorkspacePackageManager::Apt, WorkspacePackageManagerSelectionError::None};
    }

    if (operating_system == "fedora")
    {
        if (package_policy != WorkspacePackagePolicy::DnfSnapshotRequired)
            return {WorkspacePackageManager::Unsupported,
                    WorkspacePackageManagerSelectionError::PackagePolicyMismatch};
        return {WorkspacePackageManager::Dnf, WorkspacePackageManagerSelectionError::None};
    }

    return {WorkspacePackageManager::Unsupported,
            WorkspacePackageManagerSelectionError::UnsupportedOperatingSystem};
}

const std::vector<WorkspacePackageCandidate>& WorkspacePackageInventory()
{
    static const std::vector<WorkspacePackageCandidate> inventory = [] {
        std::vector<WorkspacePackageCandidate> result;
        for (const auto& blueprint : StagedBlueprints())
        {
            for (const auto& tool : blueprint.os_tools)
                AppendCandidate(result, blueprint, tool, WorkspacePackageKind::OsTool);
            for (const auto& application : blueprint.applications)
                AppendCandidate(result, blueprint, application, WorkspacePackageKind::Application);
        }
        return result;
    }();
    return inventory;
}

const char* WorkspacePackageKindName(WorkspacePackageKind kind) noexcept
{
    switch (kind)
    {
        case WorkspacePackageKind::OsTool: return "os_tool";
        case WorkspacePackageKind::Application: return "application";
    }
    return "unknown";
}

const char* WorkspacePackageManagerName(WorkspacePackageManager manager) noexcept
{
    switch (manager)
    {
        case WorkspacePackageManager::Nix: return "nix";
        case WorkspacePackageManager::Apt: return "apt";
        case WorkspacePackageManager::Dnf: return "dnf";
        case WorkspacePackageManager::Unsupported: return "unsupported";
    }
    return "unknown";
}

const char* WorkspacePackageManagerSelectionErrorName(
    WorkspacePackageManagerSelectionError error) noexcept
{
    switch (error)
    {
        case WorkspacePackageManagerSelectionError::None: return "none";
        case WorkspacePackageManagerSelectionError::MissingOperatingSystem: return "missing_operating_system";
        case WorkspacePackageManagerSelectionError::UnsupportedOperatingSystem: return "unsupported_operating_system";
        case WorkspacePackageManagerSelectionError::PackagePolicyMismatch: return "package_policy_mismatch";
    }
    return "unknown";
}

const char* WorkspacePackageRiskName(WorkspacePackageRisk risk) noexcept
{
    switch (risk)
    {
        case WorkspacePackageRisk::Standard: return "standard";
        case WorkspacePackageRisk::NetworkTool: return "network_tool";
        case WorkspacePackageRisk::DualUseSecurityTool: return "dual_use_security_tool";
        case WorkspacePackageRisk::DeviceUtility: return "device_utility";
        case WorkspacePackageRisk::InternalArtifact: return "internal_artifact";
        case WorkspacePackageRisk::UnfreeLicense: return "unfree_license";
    }
    return "unknown";
}

} // namespace sovereign::workspace
