#include "workspace_package_manager_provider.hpp"
#include "workspace_execution_manifest.hpp"

#include <iostream>
#include <memory>
#include <string>
#include <utility>

#define REQUIRE(condition) do { \
    if (!(condition)) { \
        std::cerr << "REQUIRE failed: " #condition "\\n"; \
        return 1; \
    } \
} while (false)

namespace
{

using namespace sovereign::workspace;

WorkspacePackageIdentity CompleteIdentity(WorkspacePackageManager manager)
{
    return {
        manager,
        "git",
        "2.56.1-1",
        "debian-13.8-main-snapshot-2026-12-08",
        "sha256:" + std::string(64, 'a'),
        "sha256:" + std::string(64, 'b'),
        "GPL-2.0-only",
        "sboms/apt/knowledge.cdx.json",
        "sha256:" + std::string(64, 'c'),
        "amd64"
    };
}

class FakeMetadataSource final : public WorkspacePackageMetadataSource
{
public:
    explicit FakeMetadataSource(WorkspacePackageIdentity identity)
        : identity_(std::move(identity))
    {
    }

    [[nodiscard]] WorkspacePackageResolutionResult Resolve(
        const WorkspacePackageResolutionRequest&,
        WorkspacePackageManager) const override
    {
        ++calls;
        return {true, WorkspacePackageProviderError::None, identity_};
    }

    mutable int calls{0};

private:
    WorkspacePackageIdentity identity_;
};

} // namespace

int main()
{
    using namespace sovereign::workspace;

    const auto nix = SelectWorkspacePackageManager(
        "nixos", WorkspacePackagePolicy::NixFlakeLockRequired);
    REQUIRE(nix.IsSupported());
    REQUIRE(nix.manager == WorkspacePackageManager::Nix);

    const auto debian = SelectWorkspacePackageManager(
        "debian", WorkspacePackagePolicy::AptSnapshotRequired);
    REQUIRE(debian.IsSupported());
    REQUIRE(debian.manager == WorkspacePackageManager::Apt);

    const auto ubuntu = SelectWorkspacePackageManager(
        "ubuntu", WorkspacePackagePolicy::AptSnapshotRequired);
    REQUIRE(ubuntu.IsSupported());
    REQUIRE(ubuntu.manager == WorkspacePackageManager::Apt);

    const auto fedora = SelectWorkspacePackageManager(
        "fedora", WorkspacePackagePolicy::DnfSnapshotRequired);
    REQUIRE(fedora.IsSupported());
    REQUIRE(fedora.manager == WorkspacePackageManager::Dnf);

    const auto unknown = SelectWorkspacePackageManager(
        "alpine", WorkspacePackagePolicy::AptSnapshotRequired);
    REQUIRE(!unknown.IsSupported());
    REQUIRE(unknown.manager == WorkspacePackageManager::Unsupported);
    REQUIRE(unknown.error == WorkspacePackageManagerSelectionError::UnsupportedOperatingSystem);

    const auto missing = SelectWorkspacePackageManager(
        "", WorkspacePackagePolicy::AptSnapshotRequired);
    REQUIRE(!missing.IsSupported());
    REQUIRE(missing.error == WorkspacePackageManagerSelectionError::MissingOperatingSystem);

    const auto mismatch = SelectWorkspacePackageManager(
        "debian", WorkspacePackagePolicy::DnfSnapshotRequired);
    REQUIRE(!mismatch.IsSupported());
    REQUIRE(mismatch.error == WorkspacePackageManagerSelectionError::PackagePolicyMismatch);

    REQUIRE(std::string(WorkspacePackageManagerName(
        WorkspacePackageManager::Unsupported)) == "unsupported");
    REQUIRE(std::string(WorkspacePackageManagerSelectionErrorName(
        WorkspacePackageManagerSelectionError::UnsupportedOperatingSystem)) ==
        "unsupported_operating_system");
    REQUIRE(std::string(WorkspacePackageProviderErrorName(
        WorkspacePackageProviderError::MissingOperatingSystem)) ==
        "missing_operating_system");

    WorkspacePackageCandidate default_candidate{};
    REQUIRE(default_candidate.package_manager == WorkspacePackageManager::Unsupported);
    REQUIRE(default_candidate.package_manager_selection_error ==
            WorkspacePackageManagerSelectionError::MissingOperatingSystem);
    REQUIRE(!default_candidate.install_enabled);

    const WorkspacePackageResolutionRequest resolve_request{
        "knowledge", "git", WorkspacePackageKind::OsTool};

    const auto unavailable_provider = CreatePlanOnlyWorkspacePackageManagerProvider();
    const auto unavailable = unavailable_provider->Resolve(resolve_request);
    REQUIRE(!unavailable.resolved);
    REQUIRE(unavailable.error == WorkspacePackageProviderError::MetadataSourceUnavailable);

    const auto unknown_workspace = unavailable_provider->Resolve(
        {"not-a-workspace", "git", WorkspacePackageKind::OsTool});
    REQUIRE(!unknown_workspace.resolved);
    REQUIRE(unknown_workspace.error == WorkspacePackageProviderError::UnknownWorkspace);

    auto source = std::make_shared<FakeMetadataSource>(
        CompleteIdentity(WorkspacePackageManager::Apt));
    const auto provider = CreatePlanOnlyWorkspacePackageManagerProvider(source);
    const auto resolved = provider->Resolve(resolve_request);
    REQUIRE(resolved.resolved);
    REQUIRE(resolved.error == WorkspacePackageProviderError::None);
    REQUIRE(resolved.identity.package_name == "git");
    REQUIRE(resolved.identity.package_manager == WorkspacePackageManager::Apt);
    REQUIRE(source->calls == 1);

    const WorkspacePackagePlanRequest plan_request{
        "knowledge", WorkspacePackageOperation::Install, {resolved.identity}};
    const auto planned = provider->Plan(plan_request);
    REQUIRE(planned.created);
    REQUIRE(planned.error == WorkspacePackageProviderError::None);
    REQUIRE(planned.plan.operating_system == "debian");
    REQUIRE(planned.plan.package_manager == WorkspacePackageManager::Apt);
    REQUIRE(planned.plan.owner_approval_required);
    REQUIRE(!planned.plan.execution_enabled);
    REQUIRE(planned.plan.packages.size() == 1);
    REQUIRE(planned.plan.plan_sha256.rfind("sha256:", 0) == 0);

    const auto planned_again = provider->Plan(plan_request);
    REQUIRE(planned_again.created);
    REQUIRE(planned_again.plan.plan_sha256 == planned.plan.plan_sha256);

    const auto verified = provider->Verify(planned.plan);
    REQUIRE(verified.verified);
    REQUIRE(verified.error == WorkspacePackageProviderError::None);

    auto tampered = planned.plan;
    tampered.packages.front().version = "2.56.1-2";
    REQUIRE(!provider->Verify(tampered).verified);

    const auto execute = provider->Execute(planned.plan);
    REQUIRE(!execute.completed);
    REQUIRE(!execute.outcome_unknown);
    REQUIRE(execute.error == WorkspacePackageProviderError::ExecutionDisabled);

    const auto rollback = provider->Rollback(planned.plan);
    REQUIRE(!rollback.completed);
    REQUIRE(!rollback.outcome_unknown);
    REQUIRE(rollback.error == WorkspacePackageProviderError::ExecutionDisabled);

    auto incomplete = resolved.identity;
    incomplete.source_snapshot_sha256.clear();
    const auto incomplete_plan = provider->Plan(
        {"knowledge", WorkspacePackageOperation::Install, {incomplete}});
    REQUIRE(!incomplete_plan.created);
    REQUIRE(incomplete_plan.error == WorkspacePackageProviderError::InvalidPackageIdentity);

    auto wrong_manager = resolved.identity;
    wrong_manager.package_manager = WorkspacePackageManager::Nix;
    const auto mismatched_plan = provider->Plan(
        {"knowledge", WorkspacePackageOperation::Install, {wrong_manager}});
    REQUIRE(!mismatched_plan.created);
    REQUIRE(mismatched_plan.error == WorkspacePackageProviderError::PackageManagerMismatch);

    const auto empty_plan = provider->Plan(
        {"knowledge", WorkspacePackageOperation::Install, {}});
    REQUIRE(!empty_plan.created);
    REQUIRE(empty_plan.error == WorkspacePackageProviderError::EmptyPlan);

    const auto duplicate_plan = provider->Plan(
        {"knowledge", WorkspacePackageOperation::Install,
         {resolved.identity, resolved.identity}});
    REQUIRE(!duplicate_plan.created);
    REQUIRE(duplicate_plan.error == WorkspacePackageProviderError::DuplicatePackageIdentity);

    auto wrong_source = std::make_shared<FakeMetadataSource>(
        CompleteIdentity(WorkspacePackageManager::Nix));
    const auto wrong_source_provider = CreatePlanOnlyWorkspacePackageManagerProvider(wrong_source);
    const auto rejected_resolution = wrong_source_provider->Resolve(resolve_request);
    REQUIRE(!rejected_resolution.resolved);
    REQUIRE(rejected_resolution.error == WorkspacePackageProviderError::PackageManagerMismatch);

    return 0;
}
