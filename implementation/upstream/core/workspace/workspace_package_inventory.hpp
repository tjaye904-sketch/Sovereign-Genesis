#pragma once

#include <string>
#include <vector>

namespace sovereign::workspace
{

enum class WorkspacePackagePolicy;

enum class WorkspacePackageKind
{
    OsTool,
    Application
};

enum class WorkspacePackageManager
{
    Nix,
    Apt,
    Dnf,
    Unsupported
};

enum class WorkspacePackageManagerSelectionError
{
    None,
    MissingOperatingSystem,
    UnsupportedOperatingSystem,
    PackagePolicyMismatch
};

struct WorkspacePackageManagerSelection
{
    WorkspacePackageManager manager{WorkspacePackageManager::Unsupported};
    WorkspacePackageManagerSelectionError error{
        WorkspacePackageManagerSelectionError::MissingOperatingSystem};

    [[nodiscard]] bool IsSupported() const noexcept
    {
        return error == WorkspacePackageManagerSelectionError::None &&
               manager != WorkspacePackageManager::Unsupported;
    }
};

enum class WorkspacePackageRisk
{
    Standard,
    NetworkTool,
    DualUseSecurityTool,
    DeviceUtility,
    InternalArtifact,
    UnfreeLicense
};

struct WorkspacePackageCandidate
{
    std::string workspace_slug;
    std::string candidate_name;
    WorkspacePackageKind kind{WorkspacePackageKind::OsTool};
    WorkspacePackageManager package_manager{WorkspacePackageManager::Unsupported};
    WorkspacePackageManagerSelectionError package_manager_selection_error{
        WorkspacePackageManagerSelectionError::MissingOperatingSystem};
    WorkspacePackageRisk risk{WorkspacePackageRisk::Standard};

    // Candidate names are not yet verified distribution package identities.
    std::string resolution_state{"unresolved_candidate"};
    std::string package_version;
    std::string source;
    std::string sha256;
    std::string license;
    std::string sbom_reference;

    bool install_enabled{false};
    bool owner_approval_required{true};
    bool network_scope_required{false};
    bool device_access_required{false};
    bool security_workspace_only{false};
    bool internal_build_required{false};
};

[[nodiscard]] WorkspacePackageManagerSelection SelectWorkspacePackageManager(
    const std::string& operating_system,
    WorkspacePackagePolicy package_policy);

const std::vector<WorkspacePackageCandidate>& WorkspacePackageInventory();
const char* WorkspacePackageKindName(WorkspacePackageKind kind) noexcept;
const char* WorkspacePackageManagerName(WorkspacePackageManager manager) noexcept;
const char* WorkspacePackageManagerSelectionErrorName(
    WorkspacePackageManagerSelectionError error) noexcept;
const char* WorkspacePackageRiskName(WorkspacePackageRisk risk) noexcept;

} // namespace sovereign::workspace
