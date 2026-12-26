#include "host_resource_metric_collector.hpp"

#include <cassert>
#include <cmath>
#include <memory>
#include <vector>

using namespace sovereign::observability;

namespace
{

class FakeHostResources final : public sovereign::platform::HostResourceProvider
{
public:
    sovereign::platform::HostResourceSnapshot snapshot{
        8ULL * 1024ULL * 1024ULL * 1024ULL,
        3ULL * 1024ULL * 1024ULL * 1024ULL,
        12,
        100,
        60,
        1000,
        250};
    sovereign::platform::HostResourceError error{
        sovereign::platform::HostResourceError::Unavailable};
    bool available{true};
    mutable std::size_t calls{0};

    std::expected<sovereign::platform::HostResourceSnapshot,
        sovereign::platform::HostResourceError> Snapshot() const noexcept override
    {
        ++calls;
        if (!available)
            return std::unexpected(error);
        return snapshot;
    }
};

const MetricEnvelope* Find(
    const std::vector<MetricEnvelope>& metrics,
    const std::string& id)
{
    for (const auto& metric : metrics)
    {
        if (metric.metric_id == id)
            return &metric;
    }
    return nullptr;
}

const MetricEnvelope* FindLast(
    const std::vector<MetricEnvelope>& metrics,
    const std::string& id)
{
    for (auto it = metrics.rbegin(); it != metrics.rend(); ++it)
    {
        if (it->metric_id == id)
            return &*it;
    }
    return nullptr;
}

} // namespace

int main()
{
    auto provider = std::make_shared<FakeHostResources>();
    MetricStore store(32);
    HostResourceMetricCollector collector(provider, store, "host.dell5560");

    const auto first = collector.Collect(1000);
    assert(first.Ok());
    assert(first.published_count == 6);
    assert(first.skipped_count == 1);
    assert(first.partial);
    assert(!first.evicted_oldest);
    assert(provider->calls == 1);

    auto metrics = store.Snapshot();
    assert(metrics.size() == 6);
    const auto* total = Find(metrics, "host.memory.total_bytes");
    const auto* available = Find(metrics, "host.memory.available_bytes");
    const auto* cpus = Find(metrics, "host.cpu.logical_count");
    const auto* storage_total = Find(metrics, "host.storage.root.total_bytes");
    const auto* storage_available = Find(metrics, "host.storage.root.available_bytes");
    assert(total != nullptr && total->value == 8.0 * 1024.0 * 1024.0 * 1024.0);
    assert(available != nullptr && available->value == 3.0 * 1024.0 * 1024.0 * 1024.0);
    assert(cpus != nullptr && cpus->value == 12.0);
    assert(storage_total != nullptr && storage_total->value == 1000.0);
    assert(storage_available != nullptr && storage_available->value == 250.0);
    assert(Find(metrics, "host.cpu.utilization") == nullptr);
    const auto* initial_health = Find(metrics, "host.resources.health");
    assert(initial_health != nullptr && initial_health->category == MetricCategory::Health);
    assert(initial_health->kind == MetricKind::State && initial_health->value == 1.0);
    assert(initial_health->provenance_ref == "platform.host_resources.collect");
    for (const auto& metric : metrics)
    {
        if (metric.metric_id == "host.resources.health")
            continue;
        assert(metric.category == MetricCategory::HostResource);
        assert(metric.source_id == "platform.host_resources");
        assert(metric.provenance_ref == "platform.host_resources.snapshot");
        assert(metric.scope_type == MetricScopeType::Host);
        assert(metric.scope_id == "host.dell5560");
        assert(metric.timestamp_unix_ms == 1000);
        assert(metric.quality == MetricQuality::Measured);
        assert(metric.retention == MetricRetentionClass::Transient);
    }

    provider->snapshot.cpu_total_ticks = 200;
    provider->snapshot.cpu_idle_ticks = 120;
    const auto second = collector.Collect(2000);
    assert(second.Ok());
    assert(second.published_count == 7);
    assert(second.skipped_count == 0);
    assert(!second.partial);
    metrics = store.Snapshot();
    assert(metrics.size() == 13);
    const auto* latest_health = FindLast(metrics, "host.resources.health");
    assert(latest_health != nullptr && latest_health->value == 1.0);
    const auto* utilization = Find(metrics, "host.cpu.utilization");
    assert(utilization != nullptr);
    assert(utilization->kind == MetricKind::Ratio);
    assert(utilization->unit == "ratio");
    assert(std::abs(utilization->value - 0.4) < 0.000001);

    const auto before_owner_mark = provider->calls;
    const auto owner_marked = collector.Collect(2500, MetricRetentionClass::OwnerMarked);
    assert(owner_marked.error == MetricCollectionError::PublishRejected);
    assert(owner_marked.publish_error == MetricError::OwnerApprovalRequired);
    assert(provider->calls == before_owner_mark);
    assert(store.Size() == 13);

    const auto invalid_time = collector.Collect(0);
    assert(invalid_time.error == MetricCollectionError::InvalidArgument);
    const auto missing_session = collector.Collect(1500, MetricRetentionClass::Session);
    assert(missing_session.error == MetricCollectionError::InvalidArgument);
    assert(store.Size() == 13);

    const auto session_metrics = collector.Collect(
        2500, MetricRetentionClass::Session, "session.test");
    assert(session_metrics.Ok());
    assert(session_metrics.published_count == 6);
    assert(session_metrics.skipped_count == 1);
    MetricQuery session_query;
    session_query.session_id = "session.test";
    const auto session_snapshot = store.Snapshot(session_query);
    assert(session_snapshot.size() == 6);
    assert(session_snapshot.front().retention == MetricRetentionClass::Session);
    assert(store.EndSession("session.test") == 6);
    assert(store.Size() == 13);

    provider->available = false;
    provider->error = sovereign::platform::HostResourceError::Unavailable;
    const auto unavailable = collector.Collect(3000);
    assert(unavailable.error == MetricCollectionError::SourceUnavailable);
    assert(unavailable.published_count == 2);
    metrics = store.Snapshot();
    assert(metrics.size() == 15);
    assert(metrics[metrics.size() - 2].metric_id == "host.resources.errors");
    assert(metrics[metrics.size() - 2].category == MetricCategory::Error);
    assert(metrics.back().metric_id == "host.resources.health");
    assert(metrics.back().value == 0.0);

    provider->error = sovereign::platform::HostResourceError::Malformed;
    const auto source_malformed = collector.Collect(3000);
    assert(source_malformed.error == MetricCollectionError::SourceMalformed);
    assert(source_malformed.published_count == 2);
    metrics = store.Snapshot();
    assert(metrics.size() == 17);
    assert(metrics.back().metric_id == "host.resources.health");
    assert(metrics.back().value == 0.0);

    provider->available = true;
    provider->snapshot.root_storage_available_bytes =
        provider->snapshot.root_storage_total_bytes + 1;
    const auto partial_storage = collector.Collect(3000);
    assert(partial_storage.Ok());
    assert(partial_storage.published_count == 4);
    assert(partial_storage.skipped_count == 3);
    assert(partial_storage.partial);
    assert(store.Size() == 21);
    metrics = store.Snapshot();
    assert(metrics.back().metric_id == "host.resources.health");
    assert(metrics.back().value == 1.0);

    provider->snapshot.available_memory_bytes =
        provider->snapshot.total_memory_bytes + 1;
    const auto invalid_snapshot = collector.Collect(4000);
    assert(invalid_snapshot.error == MetricCollectionError::SourceMalformed);
    assert(invalid_snapshot.published_count == 2);
    assert(store.Size() == 23);
    metrics = store.Snapshot();
    assert(metrics.back().metric_id == "host.resources.health");
    assert(metrics.back().value == 0.0);

    HostResourceMetricCollector no_provider({}, store, "host.dell5560");
    assert(no_provider.Collect(5000).error == MetricCollectionError::InvalidArgument);

    MetricStore zero_capacity(0);
    HostResourceMetricCollector zero_capacity_collector(
        provider, zero_capacity, "host.dell5560");
    const auto rejected = zero_capacity_collector.Collect(5000);
    assert(rejected.error == MetricCollectionError::PublishRejected);
    assert(rejected.publish_error == MetricError::CapacityZero);
    assert(rejected.published_count == 0);
    assert(zero_capacity.Size() == 0);

    return 0;
}
