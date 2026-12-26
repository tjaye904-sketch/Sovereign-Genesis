#include "metric_store.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace sovereign::observability
{
namespace
{

bool ValidToken(const std::string& value, std::size_t maximum) noexcept
{
    if (value.empty() || value.size() > maximum ||
        value.front() < 'a' || value.front() > 'z')
        return false;
    for (const unsigned char c : value)
    {
        if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') &&
            c != '.' && c != '_' && c != '-')
            return false;
    }
    return true;
}

bool ValidText(const std::string& value, std::size_t maximum) noexcept
{
    return !value.empty() && value.size() <= maximum &&
        value.find('\0') == std::string::npos;
}

} // namespace

const char* MetricCategoryName(MetricCategory value) noexcept
{
    switch (value)
    {
    case MetricCategory::HostResource: return "host_resource";
    case MetricCategory::Model: return "model";
    case MetricCategory::Adapter: return "adapter";
    case MetricCategory::Tool: return "tool";
    case MetricCategory::Execution: return "execution";
    case MetricCategory::Health: return "health";
    case MetricCategory::Latency: return "latency";
    case MetricCategory::Error: return "error";
    case MetricCategory::Audit: return "audit";
    }
    return "invalid";
}

const char* MetricKindName(MetricKind value) noexcept
{
    switch (value)
    {
    case MetricKind::Gauge: return "gauge";
    case MetricKind::Counter: return "counter";
    case MetricKind::Duration: return "duration";
    case MetricKind::Ratio: return "ratio";
    case MetricKind::State: return "state";
    }
    return "invalid";
}

const char* MetricScopeTypeName(MetricScopeType value) noexcept
{
    switch (value)
    {
    case MetricScopeType::System: return "system";
    case MetricScopeType::Host: return "host";
    case MetricScopeType::Workspace: return "workspace";
    case MetricScopeType::Model: return "model";
    case MetricScopeType::Adapter: return "adapter";
    case MetricScopeType::Tool: return "tool";
    case MetricScopeType::Execution: return "execution";
    }
    return "invalid";
}

const char* MetricQualityName(MetricQuality value) noexcept
{
    switch (value)
    {
    case MetricQuality::Measured: return "measured";
    case MetricQuality::Estimated: return "estimated";
    case MetricQuality::Unknown: return "unknown";
    case MetricQuality::Stale: return "stale";
    }
    return "invalid";
}

const char* MetricRetentionClassName(MetricRetentionClass value) noexcept
{
    switch (value)
    {
    case MetricRetentionClass::Transient: return "transient";
    case MetricRetentionClass::Session: return "session";
    case MetricRetentionClass::OwnerMarked: return "owner_marked";
    }
    return "invalid";
}

MetricError ValidateMetricEnvelope(const MetricEnvelope& metric) noexcept
{
    if (!ValidToken(metric.metric_id, 128) ||
        !ValidText(metric.unit, 32) ||
        !ValidToken(metric.source_id, 128) ||
        !ValidText(metric.source_version, 64) ||
        !ValidText(metric.provenance_ref, 512) ||
        !ValidText(metric.scope_id, 128) ||
        metric.workspace_id.size() > 128 ||
        metric.session_id.size() > 128 ||
        metric.timestamp_unix_ms == 0 ||
        !std::isfinite(metric.value) ||
        !std::isfinite(metric.confidence) ||
        metric.confidence < 0.0 || metric.confidence > 1.0)
        return MetricError::InvalidArgument;

    if (metric.scope_type == MetricScopeType::Workspace &&
        metric.workspace_id.empty())
        return MetricError::InvalidArgument;
    if (metric.retention == MetricRetentionClass::Session &&
        metric.session_id.empty())
        return MetricError::InvalidArgument;

    if (std::string_view(MetricCategoryName(metric.category)) == "invalid" ||
        std::string_view(MetricKindName(metric.kind)) == "invalid" ||
        std::string_view(MetricScopeTypeName(metric.scope_type)) == "invalid" ||
        std::string_view(MetricQualityName(metric.quality)) == "invalid" ||
        std::string_view(MetricRetentionClassName(metric.retention)) == "invalid")
        return MetricError::InvalidArgument;

    if (metric.quality == MetricQuality::Unknown && metric.confidence != 0.0)
        return MetricError::InvalidArgument;

    return MetricError::Ok;
}

MetricStore::MetricStore(std::size_t capacity)
    : capacity_(capacity)
{
}

MetricPublishResult MetricStore::Publish(MetricEnvelope metric)
{
    MetricPublishResult result;
    if (capacity_ == 0)
    {
        result.error = MetricError::CapacityZero;
        return result;
    }
    if (ValidateMetricEnvelope(metric) != MetricError::Ok)
    {
        result.error = MetricError::InvalidArgument;
        return result;
    }
    if (metric.retention == MetricRetentionClass::OwnerMarked)
    {
        result.error = MetricError::OwnerApprovalRequired;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (next_sequence_ == 0)
    {
        result.error = MetricError::InvalidArgument;
        return result;
    }
    if (records_.size() == capacity_)
    {
        records_.pop_front();
        result.evicted_oldest = true;
    }
    metric.sequence = next_sequence_++;
    result.sequence = metric.sequence;
    records_.push_back(std::move(metric));
    return result;
}

bool MetricStore::Matches(
    const MetricEnvelope& metric,
    const MetricQuery& query) noexcept
{
    return (!query.category || metric.category == *query.category) &&
        (!query.kind || metric.kind == *query.kind) &&
        (!query.retention || metric.retention == *query.retention) &&
        (query.source_id.empty() || metric.source_id == query.source_id) &&
        (query.scope_id.empty() || metric.scope_id == query.scope_id) &&
        (query.workspace_id.empty() || metric.workspace_id == query.workspace_id) &&
        (query.session_id.empty() || metric.session_id == query.session_id) &&
        (query.from_unix_ms == 0 || metric.timestamp_unix_ms >= query.from_unix_ms) &&
        (query.through_unix_ms == 0 || metric.timestamp_unix_ms <= query.through_unix_ms);
}

std::vector<MetricEnvelope> MetricStore::Snapshot(const MetricQuery& query) const
{
    std::lock_guard lock(mutex_);
    std::vector<MetricEnvelope> result;
    result.reserve(records_.size());
    for (const auto& metric : records_)
    {
        if (Matches(metric, query))
            result.push_back(metric);
    }
    return result;
}

std::size_t MetricStore::ClearTransient() noexcept
{
    std::lock_guard lock(mutex_);
    const auto before = records_.size();
    std::erase_if(records_, [](const MetricEnvelope& metric) {
        return metric.retention == MetricRetentionClass::Transient;
    });
    return before - records_.size();
}

std::size_t MetricStore::EndSession(const std::string& session_id) noexcept
{
    if (session_id.empty())
        return 0;
    std::lock_guard lock(mutex_);
    const auto before = records_.size();
    std::erase_if(records_, [&session_id](const MetricEnvelope& metric) {
        return metric.session_id == session_id;
    });
    return before - records_.size();
}

std::size_t MetricStore::ExpireBefore(std::uint64_t timestamp_unix_ms) noexcept
{
    if (timestamp_unix_ms == 0)
        return 0;
    std::lock_guard lock(mutex_);
    const auto before = records_.size();
    std::erase_if(records_, [timestamp_unix_ms](const MetricEnvelope& metric) {
        return metric.timestamp_unix_ms < timestamp_unix_ms;
    });
    return before - records_.size();
}

void MetricStore::Clear() noexcept
{
    std::lock_guard lock(mutex_);
    records_.clear();
}

std::size_t MetricStore::Size() const noexcept
{
    std::lock_guard lock(mutex_);
    return records_.size();
}

} // namespace sovereign::observability
