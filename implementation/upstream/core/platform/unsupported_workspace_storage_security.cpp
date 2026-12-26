#include "workspace_storage_security.hpp"

namespace sovereign::platform
{
namespace
{

class UnsupportedWorkspaceStorageSecurityProvider final : public WorkspaceStorageSecurityProvider
{
public:
    std::expected<void, WorkspaceStorageSecurityError> EnsurePrivateDirectory(
        const std::filesystem::path&) const noexcept override
    {
        return std::unexpected(WorkspaceStorageSecurityError::Unavailable);
    }

    std::expected<WorkspaceStorageVolumeInfo, WorkspaceStorageSecurityError>
    InspectEncryptedWorkspaceVolume(const std::filesystem::path&,
        std::uint32_t) const noexcept override
    {
        return std::unexpected(WorkspaceStorageSecurityError::Unavailable);
    }
};

} // namespace

std::shared_ptr<const WorkspaceStorageSecurityProvider>
CreateNativeWorkspaceStorageSecurityProvider()
{
    return std::make_shared<UnsupportedWorkspaceStorageSecurityProvider>();
}

} // namespace sovereign::platform
