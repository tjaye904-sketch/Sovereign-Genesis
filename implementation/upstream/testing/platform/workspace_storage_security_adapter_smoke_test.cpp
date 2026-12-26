#include "workspace_storage_security.hpp"

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace sovereign::platform;

int main()
{
    const auto root = std::filesystem::temp_directory_path() /
        "sovereign-workspace-storage-security-test";
    std::error_code ec;

    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    assert(!ec);

    const auto provider = CreateNativeWorkspaceStorageSecurityProvider();
    assert(provider != nullptr);

#if defined(__linux__)
    const auto private_directory = root / "private";
    const auto ensured = provider->EnsurePrivateDirectory(private_directory);
    assert(ensured);
    const auto directory_status = std::filesystem::symlink_status(private_directory, ec);
    assert(!ec && std::filesystem::is_directory(directory_status));
    assert(!std::filesystem::is_symlink(directory_status));
    const auto permissions = directory_status.permissions();
    assert((permissions & std::filesystem::perms::owner_all) ==
        std::filesystem::perms::owner_all);
    const auto nested_directory = root / "new-parent" / "nested-child";
    const auto nested_result = provider->EnsurePrivateDirectory(nested_directory);
    assert(nested_result);
    assert(std::filesystem::is_directory(nested_directory));
    assert(std::filesystem::is_directory(nested_directory.parent_path()));

    assert((permissions & (std::filesystem::perms::group_all |
        std::filesystem::perms::others_all)) == std::filesystem::perms::none);

    const auto ordinary_volume = provider->InspectEncryptedWorkspaceVolume(private_directory, 8);
    assert(!ordinary_volume);
    assert(ordinary_volume.error() == WorkspaceStorageSecurityError::NotMounted);

    const auto relative_path = provider->EnsurePrivateDirectory("relative/workspace");
    assert(!relative_path);
    assert(relative_path.error() == WorkspaceStorageSecurityError::InvalidPath);

    const auto traversal_path = provider->EnsurePrivateDirectory(root / ".." / "escaped");
    assert(!traversal_path);
    assert(traversal_path.error() == WorkspaceStorageSecurityError::InvalidPath);

    const auto file_path = root / "not-a-directory";
    {
        std::ofstream file(file_path);
        assert(file);
        file << "fixture";
    }
    const auto file_directory = provider->EnsurePrivateDirectory(file_path);
    assert(!file_directory);
    assert(file_directory.error() == WorkspaceStorageSecurityError::NotDirectory);

    const auto symlink_path = root / "symlink";
    std::filesystem::create_directory_symlink(private_directory, symlink_path, ec);
    assert(!ec);
    const auto symlink_directory = provider->EnsurePrivateDirectory(symlink_path);
    assert(!symlink_directory);
    assert(symlink_directory.error() == WorkspaceStorageSecurityError::NotDirectory);
    const auto symlink_volume = provider->InspectEncryptedWorkspaceVolume(symlink_path, 8);
    assert(!symlink_volume);
    assert(symlink_volume.error() == WorkspaceStorageSecurityError::NotDirectory);

    const auto redirected_parent = root / "redirected-parent";
    std::filesystem::create_directory_symlink(private_directory, redirected_parent, ec);
    assert(!ec);
    const auto escaped_child = redirected_parent / "child";
    const auto redirected_result = provider->EnsurePrivateDirectory(escaped_child);
    assert(!redirected_result);
    assert(redirected_result.error() == WorkspaceStorageSecurityError::NotDirectory);
    assert(!std::filesystem::exists(private_directory / "child"));

    const auto missing_volume = provider->InspectEncryptedWorkspaceVolume(root / "missing-volume", 8);
    assert(!missing_volume);
    assert(missing_volume.error() == WorkspaceStorageSecurityError::NotMounted);
    assert(!std::filesystem::exists(root / "missing-volume"));

    const auto invalid_capacity = provider->InspectEncryptedWorkspaceVolume(private_directory, 0);
    assert(!invalid_capacity);
    assert(invalid_capacity.error() == WorkspaceStorageSecurityError::InvalidPath);

    // Optional read-only integration check for a real LUKS2 workspace mount.
    if (const char* integration_path = std::getenv("SOVEREIGN_TEST_LUKS_WORKSPACE_VOLUME"))
    {
        const char* size_text = std::getenv("SOVEREIGN_TEST_LUKS_WORKSPACE_VOLUME_GIB");
        const auto expected_size = size_text == nullptr ? 32U :
            static_cast<std::uint32_t>(std::stoul(size_text));
        const auto inspection = provider->InspectEncryptedWorkspaceVolume(
            integration_path, expected_size);
        assert(inspection);
        assert(inspection->total_bytes > 0);
    }

#else
    const auto unsupported_directory = provider->EnsurePrivateDirectory(root / "unsupported");
    assert(!unsupported_directory);
    assert(unsupported_directory.error() == WorkspaceStorageSecurityError::Unavailable);
    const auto unsupported_volume = provider->InspectEncryptedWorkspaceVolume(root / "unsupported", 32);
    assert(!unsupported_volume);
    assert(unsupported_volume.error() == WorkspaceStorageSecurityError::Unavailable);
#endif

    std::filesystem::remove_all(root, ec);
    assert(!ec);
    return 0;
}
