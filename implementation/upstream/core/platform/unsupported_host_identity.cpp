#include "host_identity.hpp"

namespace sovereign::platform
{
namespace
{

class UnsupportedHostIdentityProvider final : public HostIdentityProvider
{
public:
    [[nodiscard]] std::expected<
        HostIdentitySnapshot,
        HostIdentityError> Snapshot() const noexcept override
    {
        return std::unexpected(HostIdentityError::Unavailable);
    }
};

} // namespace

std::shared_ptr<const HostIdentityProvider>
CreateNativeHostIdentityProvider()
{
    return std::make_shared<UnsupportedHostIdentityProvider>();
}

} // namespace sovereign::platform
