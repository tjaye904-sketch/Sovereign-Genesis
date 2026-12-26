#include "host_identity.hpp"
#include "node_registry.hpp"
#include "test_require.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <utility>

namespace
{

class FixedHostIdentity final : public sovereign::platform::HostIdentityProvider
{
public:
    explicit FixedHostIdentity(
        sovereign::platform::HostIdentitySnapshot snapshot)
        : snapshot_(std::move(snapshot))
    {
    }

    explicit FixedHostIdentity(sovereign::platform::HostIdentityError error)
        : error_(error)
    {
    }

    std::expected<
        sovereign::platform::HostIdentitySnapshot,
        sovereign::platform::HostIdentityError> Snapshot() const noexcept override
    {
        if (error_)
        {
            return std::unexpected(*error_);
        }
        return snapshot_;
    }

private:
    sovereign::platform::HostIdentitySnapshot snapshot_{};
    std::optional<sovereign::platform::HostIdentityError> error_;
};

std::filesystem::path MakeRoot()
{
    return std::filesystem::temp_directory_path() /
        ("sovereign-host-identity-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
}

std::string DiscoverSubstrate(
    const std::filesystem::path& root,
    std::shared_ptr<const sovereign::platform::HostIdentityProvider> provider)
{
    sovereign::node::NodeRegistry registry(nullptr, nullptr, std::move(provider));
    REQUIRE(registry.Open(root) == sovereign::node::NodeError::Ok);
    const auto candidates = registry.DiscoverCandidates({});
    REQUIRE(candidates.size() == 1U);
    const auto substrate = candidates.front().substrate;
    registry.Close();
    return substrate;
}

}

int main()
{
    using namespace sovereign;

#if defined(__linux__)
    const auto native_provider = platform::CreateNativeHostIdentityProvider();
    REQUIRE(native_provider != nullptr);
    const auto native = native_provider->Snapshot();
    REQUIRE(native.has_value());
    REQUIRE(native->platform_family == "linux");
    REQUIRE(!native->distribution_id.empty());
    REQUIRE(!native->distribution_name.empty());
#endif

    const auto root = MakeRoot();
    std::filesystem::remove_all(root);

    platform::HostIdentitySnapshot nixos;
    nixos.platform_family = "linux";
    nixos.distribution_id = "nixos";
    nixos.distribution_name = "NixOS";
    nixos.version_id = "24.11";
    nixos.pretty_name = "NixOS 24.11 (Vicuna)";
    nixos.sovereign_release_marker_present = true;
    auto nixos_provider = std::make_shared<FixedHostIdentity>(nixos);
    REQUIRE(DiscoverSubstrate(root / "nixos", nixos_provider) == "nixos-sovereign");

    nixos.sovereign_release_marker_present = false;
    auto unmarked_nixos_provider = std::make_shared<FixedHostIdentity>(nixos);
    REQUIRE(DiscoverSubstrate(root / "nixos-unmarked", unmarked_nixos_provider) == "nixos");

    platform::HostIdentitySnapshot ubuntu;
    ubuntu.platform_family = "linux";
    ubuntu.distribution_id = "ubuntu";
    ubuntu.distribution_name = "Ubuntu";
    ubuntu.version_id = "24.04";
    ubuntu.pretty_name = "Ubuntu 24.04 LTS";
    auto ubuntu_provider = std::make_shared<FixedHostIdentity>(ubuntu);
    REQUIRE(DiscoverSubstrate(root / "ubuntu", ubuntu_provider) == "ubuntu");

    auto unavailable_provider = std::make_shared<FixedHostIdentity>(
        platform::HostIdentityError::Unavailable);
    REQUIRE(DiscoverSubstrate(root / "unavailable", unavailable_provider) == "unknown");

    auto malformed_provider = std::make_shared<FixedHostIdentity>(
        platform::HostIdentityError::Malformed);
    REQUIRE(DiscoverSubstrate(root / "malformed", malformed_provider) == "unknown");

    std::filesystem::remove_all(root);
    std::cout << "host_identity_adapter_smoke_test: OK\n";
    return 0;
}
