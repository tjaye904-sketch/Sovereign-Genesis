#include "workspace_package_manager_provider.hpp"

#include "workspace_execution_manifest.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <set>
#include <utility>

#include <openssl/evp.h>

namespace sovereign::workspace
{
namespace
{

bool IsSafeToken(const std::string& value)
{
    if (value.empty())
        return false;
    for (const unsigned char ch : value)
    {
        if (ch < 0x20 || ch == 0x7f)
            return false;
    }
    return true;
}

bool IsSha256(const std::string& value)
{
    if (value.size() != 71 || value.compare(0, 7, "sha256:") != 0)
        return false;
    return std::all_of(value.begin() + 7, value.end(), [](unsigned char ch) {
        return std::isxdigit(ch) != 0;
    });
}

std::string Sha256Hex(const std::string& value)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &size, EVP_sha256(), nullptr) != 1 ||
        size != 32)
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

bool IsValidIdentity(const WorkspacePackageIdentity& identity)
{
    return identity.package_manager != WorkspacePackageManager::Unsupported &&
           IsSafeToken(identity.package_name) &&
           IsSafeToken(identity.version) &&
           IsSafeToken(identity.source_snapshot) &&
           IsSha256(identity.source_snapshot_sha256) &&
           IsSha256(identity.artifact_sha256) &&
           IsSafeToken(identity.license) &&
           IsSafeToken(identity.sbom_reference) &&
           IsSha256(identity.dependency_closure_sha256) &&
           IsSafeToken(identity.architecture);
}

std::string IdentityKey(const WorkspacePackageIdentity& identity)
{
    return std::string(WorkspacePackageManagerName(identity.package_manager)) + "\n" +
           identity.package_name + "\n" + identity.version + "\n" + identity.architecture;
}

bool IsValidOperation(WorkspacePackageOperation operation)
{
    switch (operation)
    {
        case WorkspacePackageOperation::Install:
        case WorkspacePackageOperation::Remove:
        case WorkspacePackageOperation::Upgrade:
            return true;
    }
    return false;
}

std::string CanonicalPlan(const WorkspacePackageTransactionPlan& plan)
{
    std::vector<WorkspacePackageIdentity> packages = plan.packages;
    std::sort(packages.begin(), packages.end(), [](const auto& left, const auto& right) {
        return IdentityKey(left) < IdentityKey(right);
    });

    std::string canonical =
        "sovereign-workspace-package-plan-v1\n" +
        plan.workspace_slug + "\n" +
        plan.operating_system + "\n" +
        plan.os_version + "\n" +
        WorkspacePackageManagerName(plan.package_manager) + "\n" +
        WorkspacePackageOperationName(plan.operation) + "\n" +
        plan.policy_sha256 + "\n" +
        (plan.owner_approval_required ? "1\n" : "0\n") +
        (plan.execution_enabled ? "1\n" : "0\n");

    for (const auto& package : packages)
    {
        canonical += std::string(WorkspacePackageManagerName(package.package_manager)) + "\n" +
                     package.package_name + "\n" +
                     package.version + "\n" +
                     package.source_snapshot + "\n" +
                     package.source_snapshot_sha256 + "\n" +
                     package.artifact_sha256 + "\n" +
                     package.license + "\n" +
                     package.sbom_reference + "\n" +
                     package.dependency_closure_sha256 + "\n" +
                     package.architecture + "\n";
    }
    return canonical;
}

WorkspacePackageProviderError SelectionError(
    WorkspacePackageManagerSelectionError error)
{
    switch (error)
    {
        case WorkspacePackageManagerSelectionError::None:
            return WorkspacePackageProviderError::None;
        case WorkspacePackageManagerSelectionError::MissingOperatingSystem:
            return WorkspacePackageProviderError::MissingOperatingSystem;
        case WorkspacePackageManagerSelectionError::UnsupportedOperatingSystem:
            return WorkspacePackageProviderError::UnsupportedOperatingSystem;
        case WorkspacePackageManagerSelectionError::PackagePolicyMismatch:
            return WorkspacePackageProviderError::PackagePolicyMismatch;
    }
    return WorkspacePackageProviderError::UnsupportedOperatingSystem;
}

class PlanOnlyWorkspacePackageManagerProvider final : public WorkspacePackageManagerProvider
{
public:
    explicit PlanOnlyWorkspacePackageManagerProvider(
        std::shared_ptr<const WorkspacePackageMetadataSource> metadata_source)
        : metadata_source_(std::move(metadata_source))
    {
    }

    [[nodiscard]] WorkspacePackageResolutionResult Resolve(
        const WorkspacePackageResolutionRequest& request) const override
    {
        const auto* manifest = FindExecutionManifest(request.workspace_slug);
        if (manifest == nullptr)
            return {false, WorkspacePackageProviderError::UnknownWorkspace, {}};

        if (!IsSafeToken(request.candidate_name))
            return {false, WorkspacePackageProviderError::CandidateNotFound, {}};

        const auto selection = SelectWorkspacePackageManager(
            manifest->operating_system, manifest->package_policy);
        if (!selection.IsSupported())
            return {false, SelectionError(selection.error), {}};

        if (!metadata_source_)
            return {false, WorkspacePackageProviderError::MetadataSourceUnavailable, {}};

        auto result = metadata_source_->Resolve(request, selection.manager);
        if (!result.resolved)
        {
            if (result.error == WorkspacePackageProviderError::None)
                result.error = WorkspacePackageProviderError::CandidateNotFound;
            return result;
        }

        if (!IsValidIdentity(result.identity))
            return {false, WorkspacePackageProviderError::InvalidPackageIdentity, {}};
        if (result.identity.package_manager != selection.manager)
            return {false, WorkspacePackageProviderError::PackageManagerMismatch, {}};
        return result;
    }

    [[nodiscard]] WorkspacePackagePlanResult Plan(
        const WorkspacePackagePlanRequest& request) const override
    {
        const auto* manifest = FindExecutionManifest(request.workspace_slug);
        if (manifest == nullptr)
            return {false, WorkspacePackageProviderError::UnknownWorkspace, {}};
        if (!IsValidOperation(request.operation))
            return {false, WorkspacePackageProviderError::InvalidOperation, {}};
        if (request.packages.empty())
            return {false, WorkspacePackageProviderError::EmptyPlan, {}};

        const auto selection = SelectWorkspacePackageManager(
            manifest->operating_system, manifest->package_policy);
        if (!selection.IsSupported())
            return {false, SelectionError(selection.error), {}};

        std::set<std::string> identities;
        for (const auto& identity : request.packages)
        {
            if (!IsValidIdentity(identity))
                return {false, WorkspacePackageProviderError::InvalidPackageIdentity, {}};
            if (identity.package_manager != selection.manager)
                return {false, WorkspacePackageProviderError::PackageManagerMismatch, {}};
            if (!identities.insert(IdentityKey(identity)).second)
                return {false, WorkspacePackageProviderError::DuplicatePackageIdentity, {}};
        }

        WorkspacePackageTransactionPlan plan{};
        plan.workspace_slug = manifest->workspace_slug;
        plan.operating_system = manifest->operating_system;
        plan.os_version = manifest->os_version;
        plan.package_manager = selection.manager;
        plan.operation = request.operation;
        plan.policy_sha256 = ComputeWorkspaceExecutionPolicyDigest(*manifest);
        plan.packages = request.packages;
        std::sort(plan.packages.begin(), plan.packages.end(), [](const auto& left, const auto& right) {
            return IdentityKey(left) < IdentityKey(right);
        });
        plan.owner_approval_required = true;
        plan.execution_enabled = false;
        plan.plan_sha256 = Sha256Hex(CanonicalPlan(plan));
        if (plan.policy_sha256.empty() || plan.plan_sha256.empty())
            return {false, WorkspacePackageProviderError::InvalidPlan, {}};

        return {true, WorkspacePackageProviderError::None, std::move(plan)};
    }

    [[nodiscard]] WorkspacePackageVerificationResult Verify(
        const WorkspacePackageTransactionPlan& plan) const override
    {
        const auto* manifest = FindExecutionManifest(plan.workspace_slug);
        if (manifest == nullptr)
            return {false, WorkspacePackageProviderError::UnknownWorkspace};

        const auto selection = SelectWorkspacePackageManager(
            manifest->operating_system, manifest->package_policy);
        if (!selection.IsSupported())
            return {false, SelectionError(selection.error)};

        if (!plan.owner_approval_required || plan.execution_enabled ||
            plan.operating_system != manifest->operating_system ||
            plan.os_version != manifest->os_version ||
            plan.package_manager != selection.manager ||
            plan.policy_sha256 != ComputeWorkspaceExecutionPolicyDigest(*manifest) ||
            !IsValidOperation(plan.operation) || plan.packages.empty())
            return {false, WorkspacePackageProviderError::InvalidPlan};

        std::set<std::string> identities;
        for (const auto& identity : plan.packages)
        {
            if (!IsValidIdentity(identity))
                return {false, WorkspacePackageProviderError::InvalidPackageIdentity};
            if (identity.package_manager != selection.manager)
                return {false, WorkspacePackageProviderError::PackageManagerMismatch};
            if (!identities.insert(IdentityKey(identity)).second)
                return {false, WorkspacePackageProviderError::DuplicatePackageIdentity};
        }

        if (!IsSha256(plan.plan_sha256) || plan.plan_sha256 != Sha256Hex(CanonicalPlan(plan)))
            return {false, WorkspacePackageProviderError::InvalidPlan};

        return {true, WorkspacePackageProviderError::None};
    }

    [[nodiscard]] WorkspacePackageOperationResult Execute(
        const WorkspacePackageTransactionPlan& plan) const override
    {
        const auto verification = Verify(plan);
        if (!verification.verified)
            return {false, false, verification.error};
        return {false, false, WorkspacePackageProviderError::ExecutionDisabled};
    }

    [[nodiscard]] WorkspacePackageOperationResult Rollback(
        const WorkspacePackageTransactionPlan& plan) const override
    {
        const auto verification = Verify(plan);
        if (!verification.verified)
            return {false, false, verification.error};
        return {false, false, WorkspacePackageProviderError::ExecutionDisabled};
    }

private:
    std::shared_ptr<const WorkspacePackageMetadataSource> metadata_source_;
};

} // namespace

std::shared_ptr<const WorkspacePackageManagerProvider>
CreatePlanOnlyWorkspacePackageManagerProvider(
    std::shared_ptr<const WorkspacePackageMetadataSource> metadata_source)
{
    return std::make_shared<PlanOnlyWorkspacePackageManagerProvider>(
        std::move(metadata_source));
}

const char* WorkspacePackageOperationName(WorkspacePackageOperation operation) noexcept
{
    switch (operation)
    {
        case WorkspacePackageOperation::Install: return "install";
        case WorkspacePackageOperation::Remove: return "remove";
        case WorkspacePackageOperation::Upgrade: return "upgrade";
    }
    return "unknown";
}

const char* WorkspacePackageProviderErrorName(
    WorkspacePackageProviderError error) noexcept
{
    switch (error)
    {
        case WorkspacePackageProviderError::None: return "none";
        case WorkspacePackageProviderError::UnknownWorkspace: return "unknown_workspace";
        case WorkspacePackageProviderError::MissingOperatingSystem: return "missing_operating_system";
        case WorkspacePackageProviderError::UnsupportedOperatingSystem: return "unsupported_operating_system";
        case WorkspacePackageProviderError::PackagePolicyMismatch: return "package_policy_mismatch";
        case WorkspacePackageProviderError::MetadataSourceUnavailable: return "metadata_source_unavailable";
        case WorkspacePackageProviderError::CandidateNotFound: return "candidate_not_found";
        case WorkspacePackageProviderError::InvalidPackageIdentity: return "invalid_package_identity";
        case WorkspacePackageProviderError::PackageManagerMismatch: return "package_manager_mismatch";
        case WorkspacePackageProviderError::EmptyPlan: return "empty_plan";
        case WorkspacePackageProviderError::DuplicatePackageIdentity: return "duplicate_package_identity";
        case WorkspacePackageProviderError::InvalidOperation: return "invalid_operation";
        case WorkspacePackageProviderError::InvalidPlan: return "invalid_plan";
        case WorkspacePackageProviderError::ExecutionDisabled: return "execution_disabled";
    }
    return "unknown";
}

} // namespace sovereign::workspace
