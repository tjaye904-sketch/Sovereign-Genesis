#pragma once

#include "metric_store.hpp"
#include "../platform/host_resources.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace sovereign::observability
{

enum class MetricCollectionError : std::uint8_t
{
    Ok,
    InvalidArgument,
    SourceUnavailable,
    SourceMalformed,
    PublishRejected
};

struct MetricCollectionResult
{
    MetricCollectionError error{MetricCollectionError::Ok};
    MetricError publish_error{MetricError::Ok};
    std::size_t published_count{0};
    std::size_t skipped_count{0};
    bool partial{false};
    bool evicted_oldest{false};

    [[nodiscard]] bool Ok() const noexcept
    {
        return error == MetricCollectionError::Ok;
    }
};

// Converts platform host-resource snapshots into normalized transient or
// session metrics. CPU utilization uses consecutive samples; no polling loop
// or persistence is started by the collector.
class HostResourceMetricCollector final
{
public:
    HostResourceMetricCollector(
        std::shared_ptr<const platform::HostResourceProvider> provider,
        MetricStore& store,
        std::string host_scope_id);

    [[nodiscard]] MetricCollectionResult Collect(
        std::uint64_t timestamp_unix_ms,
        MetricRetentionClass retention = MetricRetentionClass::Transient,
        const std::string& session_id = {}) const;

private:
    struct CpuSample
    {
        std::uint64_t total_ticks{0};
        std::uint64_t idle_ticks{0};
    };

    std::shared_ptr<const platform::HostResourceProvider> provider_;
    MetricStore& store_;
    std::string host_scope_id_;
    mutable std::mutex cpu_mutex_;
    mutable std::optional<CpuSample> previous_cpu_sample_;
};

} // namespace sovereign::observability
