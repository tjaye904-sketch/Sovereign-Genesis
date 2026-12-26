#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>

namespace sovereign::platform
{

struct HostIdentitySnapshot
{
    std::string platform_family;
    std::string distribution_id;
    std::string distribution_name;
    std::string version_id;
    std::string pretty_name;
    std::string id_like;
    bool sovereign_release_marker_present{false};
};

enum class HostIdentityError : std::uint8_t
{
    Unavailable,
    Malformed
};

class HostIdentityProvider
{
public:
    virtual ~HostIdentityProvider() = default;

    [[nodiscard]] virtual std::expected<
        HostIdentitySnapshot,
        HostIdentityError> Snapshot() const noexcept = 0;
};

[[nodiscard]] std::shared_ptr<const HostIdentityProvider>
CreateNativeHostIdentityProvider();

} // namespace sovereign::platform
