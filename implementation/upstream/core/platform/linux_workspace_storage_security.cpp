#include "workspace_storage_security.hpp"

#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

namespace sovereign::platform
{
namespace
{

constexpr std::uint64_t kBytesPerGib = 1024ULL * 1024ULL * 1024ULL;

WorkspaceStorageSecurityError ErrorFromErrno(int value) noexcept
{
    if (value == EACCES || value == EPERM || value == EROFS)
        return WorkspaceStorageSecurityError::PermissionDenied;
    if (value == ELOOP || value == ENOTDIR)
        return WorkspaceStorageSecurityError::NotDirectory;
    if (value == ENOENT)
        return WorkspaceStorageSecurityError::NotMounted;
    return WorkspaceStorageSecurityError::Unavailable;
}

// Walk from the filesystem root using O_NOFOLLOW for every component. This
// prevents a symlink in any ancestor from redirecting workspace storage.
int OpenDirectoryNoFollow(const std::filesystem::path& path, bool create,
    WorkspaceStorageSecurityError& error)
{
    if (path.empty() || !path.is_absolute())
    {
        error = WorkspaceStorageSecurityError::InvalidPath;
        return -1;
    }
    for (const auto& component : path)
    {
        if (component == "..")
        {
            error = WorkspaceStorageSecurityError::InvalidPath;
            return -1;
        }
    }

    const auto normalized = path.lexically_normal();
    if (normalized == normalized.root_path())
    {
        error = WorkspaceStorageSecurityError::InvalidPath;
        return -1;
    }

    const auto relative = normalized.relative_path();
    int current = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (current < 0)
    {
        error = ErrorFromErrno(errno);
        return -1;
    }

    for (auto it = relative.begin(); it != relative.end(); ++it)
    {
        const auto& name = it->native();
        if (name.empty() || name == ".")
            continue;
        const bool final_component = std::next(it) == relative.end();
        int next = ::openat(current, name.c_str(),
            O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (next < 0 && create && errno == ENOENT)
        {
            const mode_t mode = final_component ? S_IRWXU : (S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH);
            if (::mkdirat(current, name.c_str(), mode) != 0 && errno != EEXIST)
            {
                error = ErrorFromErrno(errno);
                ::close(current);
                return -1;
            }
            next = ::openat(current, name.c_str(),
                O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        }
        if (next < 0)
        {
            error = ErrorFromErrno(errno);
            ::close(current);
            return -1;
        }
        ::close(current);
        current = next;
    }
    return current;
}

class LinuxWorkspaceStorageSecurityProvider final : public WorkspaceStorageSecurityProvider
{
public:
    std::expected<void, WorkspaceStorageSecurityError> EnsurePrivateDirectory(
        const std::filesystem::path& path) const noexcept override
    {
        try
        {
            WorkspaceStorageSecurityError error = WorkspaceStorageSecurityError::Unavailable;
            const int directory = OpenDirectoryNoFollow(path, true, error);
            if (directory < 0)
                return std::unexpected(error);

            struct stat status {};
            if (::fstat(directory, &status) != 0)
            {
                const auto result = ErrorFromErrno(errno);
                ::close(directory);
                return std::unexpected(result);
            }
            if (!S_ISDIR(status.st_mode))
            {
                ::close(directory);
                return std::unexpected(WorkspaceStorageSecurityError::NotDirectory);
            }
            if (::fchmod(directory, S_IRWXU) != 0)
            {
                const auto result = ErrorFromErrno(errno);
                ::close(directory);
                return std::unexpected(result);
            }
            ::close(directory);
            return {};
        }
        catch (...)
        {
            return std::unexpected(WorkspaceStorageSecurityError::Unavailable);
        }
    }

    std::expected<WorkspaceStorageVolumeInfo, WorkspaceStorageSecurityError>
    InspectEncryptedWorkspaceVolume(const std::filesystem::path& path,
        std::uint32_t expected_size_gib) const noexcept override
    {
        try
        {
            if (expected_size_gib == 0)
                return std::unexpected(WorkspaceStorageSecurityError::InvalidPath);

            const auto normalized_path = path.lexically_normal();
            const auto parent_path = normalized_path.parent_path().empty() ? std::filesystem::path("/") : normalized_path.parent_path();
            WorkspaceStorageSecurityError error = WorkspaceStorageSecurityError::Unavailable;
            const int directory = OpenDirectoryNoFollow(path, false, error);
            if (directory < 0)
                return std::unexpected(error);

            const int parent = OpenDirectoryNoFollow(parent_path, false, error);
            if (parent < 0)
            {
                ::close(directory);
                return std::unexpected(error);
            }

            struct stat status {};
            struct stat parent_status {};
            if (::fstat(directory, &status) != 0)
            {
                const auto result = ErrorFromErrno(errno);
                ::close(parent);
                ::close(directory);
                return std::unexpected(result);
            }
            if (::fstat(parent, &parent_status) != 0)
            {
                const auto result = ErrorFromErrno(errno);
                ::close(parent);
                ::close(directory);
                return std::unexpected(result);
            }
            ::close(parent);
            if (!S_ISDIR(status.st_mode))
            {
                ::close(directory);
                return std::unexpected(WorkspaceStorageSecurityError::NotDirectory);
            }
            if (status.st_dev == parent_status.st_dev)
            {
                ::close(directory);
                return std::unexpected(WorkspaceStorageSecurityError::NotMounted);
            }

            struct statvfs volume {};
            if (::fstatvfs(directory, &volume) != 0)
            {
                const auto result = ErrorFromErrno(errno);
                ::close(directory);
                return std::unexpected(result);
            }
            if (volume.f_frsize == 0 ||
                volume.f_blocks > std::numeric_limits<std::uint64_t>::max() / volume.f_frsize)
            {
                ::close(directory);
                return std::unexpected(WorkspaceStorageSecurityError::Unavailable);
            }
            const auto total_bytes = static_cast<std::uint64_t>(volume.f_blocks) *
                static_cast<std::uint64_t>(volume.f_frsize);
            const auto limit_bytes = static_cast<std::uint64_t>(expected_size_gib) * kBytesPerGib;
            const auto minimum_bytes = (limit_bytes / 5ULL) * 4ULL +
                ((limit_bytes % 5ULL) * 4ULL) / 5ULL;
            if (total_bytes > limit_bytes || total_bytes < minimum_bytes)
            {
                ::close(directory);
                return std::unexpected(WorkspaceStorageSecurityError::CapacityMismatch);
            }

            const auto device_id = status.st_dev;
            ::close(directory);
            const auto device = std::string("/sys/dev/block/") +
                std::to_string(major(device_id)) + ":" + std::to_string(minor(device_id)) +
                "/dm/uuid";
            std::ifstream uuid_file(device);
            std::string uuid;
            const bool luks2 = uuid_file && std::getline(uuid_file, uuid) &&
                uuid.rfind("CRYPT-LUKS2-", 0) == 0;
            if (!luks2)
                return std::unexpected(WorkspaceStorageSecurityError::NotLuks2);

            return WorkspaceStorageVolumeInfo{total_bytes};
        }
        catch (...)
        {
            return std::unexpected(WorkspaceStorageSecurityError::Unavailable);
        }
    }
};

} // namespace

std::shared_ptr<const WorkspaceStorageSecurityProvider>
CreateNativeWorkspaceStorageSecurityProvider()
{
    return std::make_shared<LinuxWorkspaceStorageSecurityProvider>();
}

} // namespace sovereign::platform
