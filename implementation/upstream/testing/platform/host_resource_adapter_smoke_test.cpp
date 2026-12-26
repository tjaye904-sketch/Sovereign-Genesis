#include "host_resources.hpp"
#include "identity_verifier.hpp"
#include "node_registry.hpp"
#include "test_require.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>

namespace
{

class FixedHostResources final : public sovereign::platform::HostResourceProvider
{
public:
    explicit FixedHostResources(
        sovereign::platform::HostResourceSnapshot snapshot)
        : snapshot_(snapshot)
    {
    }

    explicit FixedHostResources(sovereign::platform::HostResourceError error)
        : error_(error)
    {
    }

    std::expected<
        sovereign::platform::HostResourceSnapshot,
        sovereign::platform::HostResourceError> Snapshot() const noexcept override
    {
        if (error_)
        {
            return std::unexpected(*error_);
        }
        return snapshot_;
    }

private:
    sovereign::platform::HostResourceSnapshot snapshot_{};
    std::optional<sovereign::platform::HostResourceError> error_;
};

}

int main()
{
    using namespace sovereign;

    const platform::HostResourceSnapshot resources{
        4ULL * 1024ULL * 1024ULL * 1024ULL,
        2ULL * 1024ULL * 1024ULL * 1024ULL,
        2U
    };
    FixedHostResources fixed(resources);
    REQUIRE(identity::DescribeArgon2Params(&fixed) == "t=2 m_kib=131072 p=2");

    FixedHostResources unavailable(platform::HostResourceError::Unavailable);
    REQUIRE(identity::DescribeArgon2Params(&unavailable) == "t=2 m_kib=32768 p=1");

#if defined(__linux__)
    const auto native_provider = platform::CreateNativeHostResourceProvider();
    REQUIRE(native_provider != nullptr);
    const auto native_snapshot = native_provider->Snapshot();
    REQUIRE(native_snapshot.has_value());
    REQUIRE(native_snapshot->total_memory_bytes > 0);
    REQUIRE(native_snapshot->available_memory_bytes <=
            native_snapshot->total_memory_bytes);
#endif

    const auto root = std::filesystem::temp_directory_path() /
        ("sovereign-host-resource-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::remove_all(root);

    auto fixed_provider = std::make_shared<FixedHostResources>(
        platform::HostResourceSnapshot{
            64ULL * 1024ULL * 1024ULL * 1024ULL,
            32ULL * 1024ULL * 1024ULL * 1024ULL,
            16U
        });
    node::NodeRegistry registry(nullptr, fixed_provider);
    REQUIRE(registry.Open(root / "fixed") == node::NodeError::Ok);
    const auto discovered = registry.DiscoverCandidates({});
    REQUIRE(discovered.size() == 1U);
    REQUIRE(discovered.front().cpu_cores == 16U);
    REQUIRE(discovered.front().ram_mb == 65536U);
    REQUIRE(discovered.front().role_hint == "compute_and_intelligence");
    REQUIRE(discovered.front().staged);
    registry.Close();

    auto unavailable_provider = std::make_shared<FixedHostResources>(
        platform::HostResourceError::Unavailable);
    node::NodeRegistry unavailable_registry(nullptr, unavailable_provider);
    REQUIRE(unavailable_registry.Open(root / "unavailable") == node::NodeError::Ok);
    const auto unavailable_candidates = unavailable_registry.DiscoverCandidates({});
    REQUIRE(unavailable_candidates.size() == 1U);
    REQUIRE(unavailable_candidates.front().cpu_cores == 0U);
    REQUIRE(unavailable_candidates.front().ram_mb == 0U);
    unavailable_registry.Close();

    std::filesystem::remove_all(root);
    std::cout << "host_resource_adapter_smoke_test: OK\n";
    return 0;
}
