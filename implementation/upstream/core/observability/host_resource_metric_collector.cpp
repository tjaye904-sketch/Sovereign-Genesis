#include "host_resource_metric_collector.hpp"

#include <array>
#include <utility>
#include <vector>

namespace sovereign::observability
{
namespace
{

MetricEnvelope MakeMetric(
    const char* metric_id,
    double value,
    const char* unit,
    const std::string& host_scope_id,
    std::uint64_t timestamp_unix_ms,
    MetricKind kind,
    MetricRetentionClass retention,
    const std::string& session_id)
{
    MetricEnvelope metric;
    metric.metric_id = metric_id;
    metric.category = MetricCategory::HostResource;
    metric.kind = kind;
    metric.value = value;
    metric.unit = unit;
    metric.source_id = "platform.host_resources";
    metric.source_version = "1";
    metric.provenance_ref = "platform.host_resources.snapshot";
    metric.scope_type = MetricScopeType::Host;
    metric.scope_id = host_scope_id;
    metric.session_id = session_id;
    metric.timestamp_unix_ms = timestamp_unix_ms;
    metric.confidence = 1.0;
    metric.quality = MetricQuality::Measured;
    metric.retention = retention;
    return metric;
}

struct HealthPublishSummary
{
    std::size_t published_count{0};
    bool evicted_oldest{false};
};

HealthPublishSummary PublishCollectionHealth(
    MetricStore& store,
    const std::string& host_scope_id,
    std::uint64_t timestamp_unix_ms,
    MetricRetentionClass retention,
    const std::string& session_id,
    bool healthy) noexcept
{
    HealthPublishSummary summary;
    try
    {
        const auto publish = [&](const char* metric_id, MetricCategory category,
                                 MetricKind kind, double value, const char* unit) {
            auto metric = MakeMetric(metric_id, value, unit, host_scope_id,
                timestamp_unix_ms, kind, retention, session_id);
            metric.category = category;
            metric.provenance_ref = "platform.host_resources.collect";
            const auto result = store.Publish(std::move(metric));
            if (result.Ok())
            {
                ++summary.published_count;
                summary.evicted_oldest = summary.evicted_oldest || result.evicted_oldest;
            }
        };

        if (!healthy)
            publish("host.resources.errors", MetricCategory::Error,
                MetricKind::Counter, 1.0, "count");
        publish("host.resources.health", MetricCategory::Health,
            MetricKind::State, healthy ? 1.0 : 0.0, "boolean");
    }
    catch (...)
    {
        // Health telemetry is best-effort and cannot change collection results.
    }
    return summary;
}

} // namespace

HostResourceMetricCollector::HostResourceMetricCollector(
    std::shared_ptr<const platform::HostResourceProvider> provider,
    MetricStore& store,
    std::string host_scope_id)
    : provider_(std::move(provider))
    , store_(store)
    , host_scope_id_(std::move(host_scope_id))
{
}

MetricCollectionResult HostResourceMetricCollector::Collect(
    std::uint64_t timestamp_unix_ms,
    MetricRetentionClass retention,
    const std::string& session_id) const
{
    MetricCollectionResult result;
    if (!provider_ || timestamp_unix_ms == 0 ||
        (retention == MetricRetentionClass::Session && session_id.empty()) ||
        (retention != MetricRetentionClass::Session && !session_id.empty()))
    {
        result.error = MetricCollectionError::InvalidArgument;
        return result;
    }

    if (retention == MetricRetentionClass::OwnerMarked)
    {
        result.error = MetricCollectionError::PublishRejected;
        result.publish_error = MetricError::OwnerApprovalRequired;
        return result;
    }

    if (store_.Capacity() == 0)
    {
        result.error = MetricCollectionError::PublishRejected;
        result.publish_error = MetricError::CapacityZero;
        return result;
    }

    const auto snapshot = provider_->Snapshot();
    if (!snapshot)
    {
        result.error = snapshot.error() == platform::HostResourceError::Unavailable
            ? MetricCollectionError::SourceUnavailable
            : MetricCollectionError::SourceMalformed;
        const auto health = PublishCollectionHealth(
            store_, host_scope_id_, timestamp_unix_ms, retention, session_id, false);
        result.published_count += health.published_count;
        result.evicted_oldest = result.evicted_oldest || health.evicted_oldest;
        return result;
    }

    if (snapshot->total_memory_bytes == 0 ||
        snapshot->available_memory_bytes > snapshot->total_memory_bytes ||
        snapshot->logical_cpu_count == 0)
    {
        result.error = MetricCollectionError::SourceMalformed;
        const auto health = PublishCollectionHealth(
            store_, host_scope_id_, timestamp_unix_ms, retention, session_id, false);
        result.published_count += health.published_count;
        result.evicted_oldest = result.evicted_oldest || health.evicted_oldest;
        return result;
    }

    std::vector<MetricEnvelope> metrics;
    metrics.reserve(6);
    metrics.push_back(MakeMetric(
        "host.memory.total_bytes",
        static_cast<double>(snapshot->total_memory_bytes),
        "bytes", host_scope_id_, timestamp_unix_ms, MetricKind::Gauge,
        retention, session_id));
    metrics.push_back(MakeMetric(
        "host.memory.available_bytes",
        static_cast<double>(snapshot->available_memory_bytes),
        "bytes", host_scope_id_, timestamp_unix_ms, MetricKind::Gauge,
        retention, session_id));
    metrics.push_back(MakeMetric(
        "host.cpu.logical_count",
        static_cast<double>(snapshot->logical_cpu_count),
        "cpus", host_scope_id_, timestamp_unix_ms, MetricKind::Gauge,
        retention, session_id));

    if (snapshot->root_storage_total_bytes > 0 &&
        snapshot->root_storage_available_bytes <= snapshot->root_storage_total_bytes)
    {
        metrics.push_back(MakeMetric(
            "host.storage.root.total_bytes",
            static_cast<double>(snapshot->root_storage_total_bytes),
            "bytes", host_scope_id_, timestamp_unix_ms, MetricKind::Gauge,
            retention, session_id));
        metrics.push_back(MakeMetric(
            "host.storage.root.available_bytes",
            static_cast<double>(snapshot->root_storage_available_bytes),
            "bytes", host_scope_id_, timestamp_unix_ms, MetricKind::Gauge,
            retention, session_id));
    }
    else
    {
        result.skipped_count += 2;
    }

    bool cpu_utilization_added = false;
    if (snapshot->cpu_total_ticks > 0 &&
        snapshot->cpu_idle_ticks <= snapshot->cpu_total_ticks)
    {
        std::lock_guard lock(cpu_mutex_);
        const CpuSample current{
            snapshot->cpu_total_ticks,
            snapshot->cpu_idle_ticks};

        if (previous_cpu_sample_ &&
            current.total_ticks >= previous_cpu_sample_->total_ticks &&
            current.idle_ticks >= previous_cpu_sample_->idle_ticks)
        {
            const auto total_delta =
                current.total_ticks - previous_cpu_sample_->total_ticks;
            const auto idle_delta =
                current.idle_ticks - previous_cpu_sample_->idle_ticks;
            if (total_delta > 0 && idle_delta <= total_delta)
            {
                const auto busy_delta = total_delta - idle_delta;
                const double utilization =
                    static_cast<double>(busy_delta) / static_cast<double>(total_delta);
                metrics.push_back(MakeMetric(
                    "host.cpu.utilization",
                    utilization,
                    "ratio", host_scope_id_, timestamp_unix_ms, MetricKind::Ratio,
                    retention, session_id));
                cpu_utilization_added = true;
            }
        }

        if (!previous_cpu_sample_ ||
            (current.total_ticks >= previous_cpu_sample_->total_ticks &&
                current.idle_ticks >= previous_cpu_sample_->idle_ticks))
            previous_cpu_sample_ = current;
    }

    if (!cpu_utilization_added)
        ++result.skipped_count;
    result.partial = result.skipped_count != 0;

    for (const auto& metric : metrics)
    {
        if (ValidateMetricEnvelope(metric) != MetricError::Ok)
        {
            result.error = MetricCollectionError::InvalidArgument;
            return result;
        }
    }

    for (const auto& metric : metrics)
    {
        const auto published = store_.Publish(metric);
        if (!published.Ok())
        {
            result.error = MetricCollectionError::PublishRejected;
            result.publish_error = published.error;
            return result;
        }
        ++result.published_count;
        result.evicted_oldest = result.evicted_oldest || published.evicted_oldest;
    }

    const auto health = PublishCollectionHealth(
        store_, host_scope_id_, timestamp_unix_ms, retention, session_id, true);
    result.published_count += health.published_count;
    result.evicted_oldest = result.evicted_oldest || health.evicted_oldest;
    return result;
}

} // namespace sovereign::observability
