#include "metric_store.hpp"

#include <cassert>
#include <cmath>
#include <limits>
#include <utility>

using namespace sovereign::observability;

namespace
{

MetricEnvelope CpuMetric(
    std::uint64_t timestamp,
    MetricRetentionClass retention = MetricRetentionClass::Transient,
    std::string session = {})
{
    MetricEnvelope metric;
    metric.metric_id = "host.cpu.utilization";
    metric.category = MetricCategory::HostResource;
    metric.kind = MetricKind::Ratio;
    metric.value = 0.42;
    metric.unit = "ratio";
    metric.source_id = "procfs.cpu";
    metric.source_version = "1";
    metric.provenance_ref = "procfs:/proc/stat";
    metric.scope_type = MetricScopeType::Host;
    metric.scope_id = "host-test";
    metric.session_id = std::move(session);
    metric.timestamp_unix_ms = timestamp;
    metric.confidence = 1.0;
    metric.quality = MetricQuality::Measured;
    metric.retention = retention;
    return metric;
}

} // namespace

int main()
{
    const auto valid = CpuMetric(1000);
    assert(ValidateMetricEnvelope(valid) == MetricError::Ok);
    assert(std::string(MetricCategoryName(valid.category)) == "host_resource");
    assert(std::string(MetricKindName(valid.kind)) == "ratio");
    assert(std::string(MetricScopeTypeName(valid.scope_type)) == "host");
    assert(std::string(MetricQualityName(valid.quality)) == "measured");
    assert(std::string(MetricRetentionClassName(valid.retention)) == "transient");

    auto invalid = valid;
    invalid.metric_id = "Host.CPU";
    assert(ValidateMetricEnvelope(invalid) == MetricError::InvalidArgument);
    invalid = valid;
    invalid.value = std::numeric_limits<double>::infinity();
    assert(ValidateMetricEnvelope(invalid) == MetricError::InvalidArgument);
    invalid = valid;
    invalid.confidence = 1.01;
    assert(ValidateMetricEnvelope(invalid) == MetricError::InvalidArgument);
    invalid = valid;
    invalid.timestamp_unix_ms = 0;
    assert(ValidateMetricEnvelope(invalid) == MetricError::InvalidArgument);
    invalid = valid;
    invalid.scope_type = MetricScopeType::Workspace;
    assert(ValidateMetricEnvelope(invalid) == MetricError::InvalidArgument);
    invalid = valid;
    invalid.retention = MetricRetentionClass::Session;
    assert(ValidateMetricEnvelope(invalid) == MetricError::InvalidArgument);
    invalid = valid;
    invalid.quality = MetricQuality::Unknown;
    assert(ValidateMetricEnvelope(invalid) == MetricError::InvalidArgument);

    MetricStore store(2);
    const auto first = store.Publish(CpuMetric(1000));
    assert(first.Ok() && first.sequence == 1 && !first.evicted_oldest);
    auto model = CpuMetric(2000);
    model.metric_id = "model.inference.latency";
    model.category = MetricCategory::Model;
    model.kind = MetricKind::Duration;
    model.value = 21.5;
    model.unit = "ms";
    model.source_id = "ollama.router";
    model.provenance_ref = "model-router:inference";
    const auto second = store.Publish(model);
    assert(second.Ok() && second.sequence == 2 && !second.evicted_oldest);
    const auto third = store.Publish(CpuMetric(3000));
    assert(third.Ok() && third.sequence == 3 && third.evicted_oldest);
    assert(store.Size() == 2);

    const auto snapshot = store.Snapshot();
    assert(snapshot.size() == 2);
    assert(snapshot[0].sequence == 2);
    assert(snapshot[1].sequence == 3);

    MetricQuery model_query;
    model_query.category = MetricCategory::Model;
    model_query.source_id = "ollama.router";
    const auto models = store.Snapshot(model_query);
    assert(models.size() == 1 && models.front().metric_id == "model.inference.latency");

    MetricQuery time_query;
    time_query.from_unix_ms = 2500;
    assert(store.Snapshot(time_query).size() == 1);

    auto owner_marked = CpuMetric(4000, MetricRetentionClass::OwnerMarked);
    const auto denied_owner_mark = store.Publish(owner_marked);
    assert(denied_owner_mark.error == MetricError::OwnerApprovalRequired);
    MetricStore retention_store(8);
    assert(retention_store.Publish(CpuMetric(1000)).Ok());
    assert(retention_store.Publish(CpuMetric(
        2000, MetricRetentionClass::Session, "session-a")).Ok());
    assert(retention_store.Publish(CpuMetric(
        3000, MetricRetentionClass::Session, "session-b")).Ok());
    assert(retention_store.Publish(CpuMetric(
        4000, MetricRetentionClass::Session, "session-c")).Ok());

    assert(retention_store.ClearTransient() == 1);
    assert(retention_store.Size() == 3);
    assert(retention_store.EndSession("session-a") == 1);
    assert(retention_store.Size() == 2);
    assert(retention_store.ExpireBefore(3500) == 1);
    assert(retention_store.Size() == 1);
    assert(retention_store.Snapshot().front().session_id == "session-c");
    retention_store.Clear();
    assert(retention_store.Size() == 0);

    MetricStore zero_capacity(0);
    assert(zero_capacity.Publish(valid).error == MetricError::CapacityZero);

    return 0;
}
