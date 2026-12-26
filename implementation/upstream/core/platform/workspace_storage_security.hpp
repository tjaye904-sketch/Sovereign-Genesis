#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>

namespace sovereign::platform
{

enum class WorkspaceStorageSecurityError : std::uint8_t
{
    Unavailable,
    InvalidPath,
    NotDirectory,
    NotMounted,
    CapacityMismatch,
    NotLuks2,
    PermissionDenied
};

struct WorkspaceStorageVolumeInfo
{
    std::uint64_t total_bytes{};
};

// Host boundary for private workspace directories and encrypted persistent volumes.
// A successful inspection means the path is a separate LUKS2-backed filesystem
// whose capacity is within the catalogued limit. It does not authorize access.
class WorkspaceStorageSecurityProvider
{
public:
    virtual ~WorkspaceStorageSecurityProvider() = default;

    // Creates missing components without following symlinks and applies private mode to the leaf.
    [[nodiscard]] virtual std::expected<void, WorkspaceStorageSecurityError>
        EnsurePrivateDirectory(const std::filesystem::path& path) const noexcept = 0;

    // Requires an existing separate filesystem backed by a LUKS2 mapper and within 80-100% of the catalog limit.
    [[nodiscard]] virtual std::expected<WorkspaceStorageVolumeInfo, WorkspaceStorageSecurityError>
        InspectEncryptedWorkspaceVolume(const std::filesystem::path& path,
            std::uint32_t expected_size_gib) const noexcept = 0;
};

[[nodiscard]] std::shared_ptr<const WorkspaceStorageSecurityProvider>
    CreateNativeWorkspaceStorageSecurityProvider();

} // namespace sovereign::platform
