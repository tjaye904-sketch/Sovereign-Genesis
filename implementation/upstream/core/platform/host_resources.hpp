#pragma once

#include <cstdint>
#include <expected>
#include <memory>

namespace sovereign::platform
{

struct HostResourceSnapshot
{
    std::uint64_t total_memory_bytes{0};
    std::uint64_t available_memory_bytes{0};
    std::uint32_t logical_cpu_count{0};
    std::uint64_t cpu_total_ticks{0};
    std::uint64_t cpu_idle_ticks{0};
    std::uint64_t root_storage_total_bytes{0};
    std::uint64_t root_storage_available_bytes{0};
};

enum class HostResourceError : std::uint8_t
{
    Unavailable,
    Malformed
};

class HostResourceProvider
{
public:
    virtual ~HostResourceProvider() = default;

    [[nodiscard]] virtual std::expected<
        HostResourceSnapshot,
        HostResourceError> Snapshot() const noexcept = 0;
};

[[nodiscard]] std::shared_ptr<const HostResourceProvider>
CreateNativeHostResourceProvider();

} // namespace sovereign::platform
