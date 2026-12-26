#include "runtime_provider_bootstrap.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>

int main()
{
    const auto root = std::filesystem::temp_directory_path() /
        "sovereign-provider-bootstrap-startup-smoke";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "runtime-provider");
    std::filesystem::permissions(root / "runtime-provider",
        std::filesystem::perms::owner_all, std::filesystem::perm_options::replace);

    const auto result = sovereign::daemon::QualifyRuntimeProviderAtStartup(
        root, root / "credential", root / "catalog.tsv");
    assert(!result.ready);
    assert(result.state == sovereign::workspace_runtime::ProviderBootstrapState::TrustStoreNotDurable);
    assert(result.detail.find("existing_private_owner_managed_trust_database_required") != std::string::npos);
    assert(!std::filesystem::exists(root / "runtime-provider" / "trust.sqlite"));
    assert(!std::filesystem::exists(root / "runtime-provider" / "replay.sqlite"));

    // The catalog loader rejects symlink targets and malformed rows without
    // creating or enrolling trust state.
    std::filesystem::copy_file(__FILE__, root / "runtime-provider" / "trust.sqlite");
    std::filesystem::copy_file(__FILE__, root / "runtime-provider" / "replay.sqlite");
    std::filesystem::permissions(root / "runtime-provider" / "trust.sqlite",
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
            std::filesystem::perms::group_read,
        std::filesystem::perm_options::replace);
    std::filesystem::permissions(root / "runtime-provider" / "replay.sqlite",
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);
    const auto permissive_store = sovereign::daemon::QualifyRuntimeProviderAtStartup(
        root, root / "credential", root / "catalog.tsv");
    assert(!permissive_store.ready);
    assert(permissive_store.state == sovereign::workspace_runtime::ProviderBootstrapState::TrustStoreNotDurable);
    assert(permissive_store.detail.find("existing_private_owner_managed_trust_database_required") != std::string::npos);

    std::filesystem::permissions(root / "runtime-provider" / "trust.sqlite",
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);
    std::filesystem::permissions(root / "runtime-provider" / "replay.sqlite",
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);
    const auto catalog = root / "catalog.tsv";
    {
        std::ofstream output(catalog);
        output << "broken\tcontainer\tsha256:bad\timage\t1\t512\t64\textra\n";
    }
    const auto malformed = sovereign::daemon::QualifyRuntimeProviderAtStartup(
        root, root / "credential", catalog);
    assert(!malformed.ready);
    assert(malformed.state == sovereign::workspace_runtime::ProviderBootstrapState::WorkspaceCatalogInvalid);
    assert(malformed.detail.find("workspace_catalog") != std::string::npos);

    std::filesystem::remove_all(root, ec);
    return 0;
}
