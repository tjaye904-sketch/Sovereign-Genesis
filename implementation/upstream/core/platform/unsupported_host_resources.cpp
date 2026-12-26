#include "host_resources.hpp"

namespace sovereign::platform
{
namespace
{

class UnsupportedHostResourceProvider final : public HostResourceProvider
{
public:
    [[nodiscard]] std::expected<
        HostResourceSnapshot,
        HostResourceError> Snapshot() const noexcept override
    {
        return std::unexpected(HostResourceError::Unavailable);
    }
};

} // namespace

std::shared_ptr<const HostResourceProvider>
CreateNativeHostResourceProvider()
{
    return std::make_shared<UnsupportedHostResourceProvider>();
}

} // namespace sovereign::platform
