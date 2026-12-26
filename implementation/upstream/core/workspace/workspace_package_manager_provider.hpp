#pragma once

#include "workspace_package_inventory.hpp"

#include <memory>
#include <string>
#include <vector>

namespace sovereign::workspace
{

enum class WorkspacePackageOperation
{
    Install,
    Remove,
    Upgrade
};

enum class WorkspacePackageProviderError
{
    None,
    UnknownWorkspace,
    MissingOperatingSystem,
    UnsupportedOperatingSystem,
    PackagePolicyMismatch,
    MetadataSourceUnavailable,
    CandidateNotFound,
    InvalidPackageIdentity,
    PackageManagerMismatch,
    EmptyPlan,
    DuplicatePackageIdentity,
    InvalidOperation,
    InvalidPlan,
    ExecutionDisabled
};

struct WorkspacePackageIdentity
{
    WorkspacePackageManager package_manager{WorkspacePackageManager::Unsupported};
    std::string package_name;
    std::string version;
    std::string source_snapshot;
    std::string source_snapshot_sha256;
    std::string artifact_sha256;
    std::string license;
    std::string sbom_reference;
    std::string dependency_closure_sha256;
    std::string architecture;
};

struct WorkspacePackageResolutionRequest
{
    std::string workspace_slug;
    std::string candidate_name;
    WorkspacePackageKind kind{WorkspacePackageKind::OsTool};
};

struct WorkspacePackageResolutionResult
{
    bool resolved{false};
    WorkspacePackageProviderError error{WorkspacePackageProviderError::MetadataSourceUnavailable};
    WorkspacePackageIdentity identity;
};

struct WorkspacePackagePlanRequest
{
    std::string workspace_slug;
    WorkspacePackageOperation operation{WorkspacePackageOperation::Install};
    std::vector<WorkspacePackageIdentity> packages;
};

struct WorkspacePackageTransactionPlan
{
    std::string workspace_slug;
    std::string operating_system;
    std::string os_version;
    WorkspacePackageManager package_manager{WorkspacePackageManager::Unsupported};
    WorkspacePackageOperation operation{WorkspacePackageOperation::Install};
    std::string policy_sha256;
    std::vector<WorkspacePackageIdentity> packages;
    bool owner_approval_required{true};
    bool execution_enabled{false};
    std::string plan_sha256;
};

struct WorkspacePackagePlanResult
{
    bool created{false};
    WorkspacePackageProviderError error{WorkspacePackageProviderError::InvalidPlan};
    WorkspacePackageTransactionPlan plan;
};

struct WorkspacePackageVerificationResult
{
    bool verified{false};
    WorkspacePackageProviderError error{WorkspacePackageProviderError::InvalidPlan};
};

struct WorkspacePackageOperationResult
{
    bool completed{false};
    bool outcome_unknown{false};
    WorkspacePackageProviderError error{WorkspacePackageProviderError::ExecutionDisabled};
};

// Metadata is injected as a read-only source. It may be backed by a pinned
// resolution dataset; it is not a package-manager executable or trust grant.
class WorkspacePackageMetadataSource
{
public:
    virtual ~WorkspacePackageMetadataSource() = default;

    [[nodiscard]] virtual WorkspacePackageResolutionResult Resolve(
        const WorkspacePackageResolutionRequest& request,
        WorkspacePackageManager manager) const = 0;
};

// The initial provider resolves only through an injected metadata source,
// creates deterministic owner-reviewable plans, and deliberately refuses
// execution/rollback until package trust, policy, approval, and recovery gates
// have their own qualified implementations.
class WorkspacePackageManagerProvider
{
public:
    virtual ~WorkspacePackageManagerProvider() = default;

    [[nodiscard]] virtual WorkspacePackageResolutionResult Resolve(
        const WorkspacePackageResolutionRequest& request) const = 0;

    [[nodiscard]] virtual WorkspacePackagePlanResult Plan(
        const WorkspacePackagePlanRequest& request) const = 0;

    [[nodiscard]] virtual WorkspacePackageVerificationResult Verify(
        const WorkspacePackageTransactionPlan& plan) const = 0;

    [[nodiscard]] virtual WorkspacePackageOperationResult Execute(
        const WorkspacePackageTransactionPlan& plan) const = 0;

    [[nodiscard]] virtual WorkspacePackageOperationResult Rollback(
        const WorkspacePackageTransactionPlan& plan) const = 0;
};

[[nodiscard]] std::shared_ptr<const WorkspacePackageManagerProvider>
CreatePlanOnlyWorkspacePackageManagerProvider(
    std::shared_ptr<const WorkspacePackageMetadataSource> metadata_source = {});

[[nodiscard]] const char* WorkspacePackageOperationName(
    WorkspacePackageOperation operation) noexcept;

[[nodiscard]] const char* WorkspacePackageProviderErrorName(
    WorkspacePackageProviderError error) noexcept;

} // namespace sovereign::workspace
