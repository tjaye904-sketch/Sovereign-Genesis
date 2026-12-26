#include "host_resources.hpp"

#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <thread>
#include <sys/statvfs.h>

namespace sovereign::platform
{
namespace
{

bool AddCounter(std::uint64_t& total, std::uint64_t value) noexcept
{
    if (value > std::numeric_limits<std::uint64_t>::max() - total)
        return false;
    total += value;
    return true;
}

bool ReadCpuCounters(
    std::uint64_t& total_ticks,
    std::uint64_t& idle_ticks) noexcept
{
    std::ifstream input("/proc/stat");
    std::string line;
    if (!input || !std::getline(input, line))
        return false;

    std::istringstream row(line);
    std::string label;
    std::uint64_t user = 0;
    std::uint64_t nice = 0;
    std::uint64_t system = 0;
    std::uint64_t idle = 0;
    std::uint64_t iowait = 0;
    std::uint64_t irq = 0;
    std::uint64_t softirq = 0;
    std::uint64_t steal = 0;
    if (!(row >> label >> user >> nice >> system >> idle >> iowait >> irq >> softirq) ||
        label != "cpu")
        return false;
    static_cast<void>(row >> steal);

    total_ticks = 0;
    if (!AddCounter(total_ticks, user) ||
        !AddCounter(total_ticks, nice) ||
        !AddCounter(total_ticks, system) ||
        !AddCounter(total_ticks, idle) ||
        !AddCounter(total_ticks, iowait) ||
        !AddCounter(total_ticks, irq) ||
        !AddCounter(total_ticks, softirq) ||
        !AddCounter(total_ticks, steal))
        return false;

    idle_ticks = idle;
    return AddCounter(idle_ticks, iowait) && idle_ticks <= total_ticks;
}

void ReadRootStorage(HostResourceSnapshot& snapshot) noexcept
{
    struct statvfs stats
    {
    };
    if (statvfs("/", &stats) != 0)
        return;

    const auto block_size = static_cast<std::uint64_t>(
        stats.f_frsize != 0 ? stats.f_frsize : stats.f_bsize);
    const auto total_blocks = static_cast<std::uint64_t>(stats.f_blocks);
    const auto available_blocks = static_cast<std::uint64_t>(stats.f_bavail);
    if (block_size == 0 ||
        total_blocks > std::numeric_limits<std::uint64_t>::max() / block_size ||
        available_blocks > std::numeric_limits<std::uint64_t>::max() / block_size ||
        available_blocks > total_blocks)
        return;

    snapshot.root_storage_total_bytes = total_blocks * block_size;
    snapshot.root_storage_available_bytes = available_blocks * block_size;
}

class LinuxHostResourceProvider final : public HostResourceProvider
{
public:
    [[nodiscard]] std::expected<
        HostResourceSnapshot,
        HostResourceError> Snapshot() const noexcept override
    {
        try
        {
            std::ifstream input("/proc/meminfo");
            if (!input)
                return std::unexpected(HostResourceError::Unavailable);

            std::uint64_t total_kib = 0;
            std::uint64_t available_kib = 0;
            std::uint64_t free_kib = 0;
            bool has_available = false;

            std::string line;
            while (std::getline(input, line))
            {
                std::istringstream row(line);
                std::string key;
                std::uint64_t value = 0;
                std::string unit;
                if (!(row >> key >> value >> unit) || unit != "kB")
                    continue;

                if (key == "MemTotal:")
                    total_kib = value;
                else if (key == "MemAvailable:")
                {
                    available_kib = value;
                    has_available = true;
                }
                else if (key == "MemFree:")
                    free_kib = value;
            }

            constexpr auto max_kib =
                std::numeric_limits<std::uint64_t>::max() / 1024ULL;
            if (total_kib == 0 || total_kib > max_kib ||
                available_kib > max_kib || free_kib > max_kib)
                return std::unexpected(HostResourceError::Malformed);

            if (!has_available)
                available_kib = free_kib;
            if (available_kib > total_kib)
                return std::unexpected(HostResourceError::Malformed);

            HostResourceSnapshot snapshot;
            snapshot.total_memory_bytes = total_kib * 1024ULL;
            snapshot.available_memory_bytes = available_kib * 1024ULL;
            snapshot.logical_cpu_count = std::thread::hardware_concurrency();
            static_cast<void>(ReadCpuCounters(
                snapshot.cpu_total_ticks, snapshot.cpu_idle_ticks));
            ReadRootStorage(snapshot);
            return snapshot;
        }
        catch (...)
        {
            return std::unexpected(HostResourceError::Unavailable);
        }
    }
};

} // namespace

std::shared_ptr<const HostResourceProvider>
CreateNativeHostResourceProvider()
{
    return std::make_shared<LinuxHostResourceProvider>();
}

} // namespace sovereign::platform
