#pragma once

#include <cstdint>
#include <string>

namespace sovereign::observability
{

enum class MetricCategory : std::uint8_t
{
    HostResource, Model, Adapter, Tool, Execution, Health, Latency, Error, Audit
};

enum class MetricKind : std::uint8_t
{
    Gauge, Counter, Duration, Ratio, State
};

enum class MetricScopeType : std::uint8_t
{
    System, Host, Workspace, Model, Adapter, Tool, Execution
};

enum class MetricQuality : std::uint8_t
{
    Measured, Estimated, Unknown, Stale
};

enum class MetricRetentionClass : std::uint8_t
{
    Transient, Session, OwnerMarked
};

enum class MetricError : std::uint8_t
{
    Ok, InvalidArgument, OwnerApprovalRequired, CapacityZero
};

struct MetricEnvelope
{
    std::string metric_id;
    MetricCategory category{MetricCategory::Health};
    MetricKind kind{MetricKind::Gauge};
    double value{0.0};
    std::string unit;

    // Collector identity and evidence reference; never raw sensor/model payloads.
    std::string source_id;
    std::string source_version;
    std::string provenance_ref;

    MetricScopeType scope_type{MetricScopeType::System};
    std::string scope_id;
    std::string workspace_id;
    std::string session_id;

    std::uint64_t timestamp_unix_ms{0};
    double confidence{0.0};
    MetricQuality quality{MetricQuality::Unknown};
    MetricRetentionClass retention{MetricRetentionClass::Transient};
    std::uint64_t sequence{0}; // assigned by MetricStore
};

struct MetricPublishResult
{
    MetricError error{MetricError::Ok};
    std::uint64_t sequence{0};
    bool evicted_oldest{false};
    [[nodiscard]] bool Ok() const noexcept { return error == MetricError::Ok; }
};

[[nodiscard]] const char* MetricCategoryName(MetricCategory value) noexcept;
[[nodiscard]] const char* MetricKindName(MetricKind value) noexcept;
[[nodiscard]] const char* MetricScopeTypeName(MetricScopeType value) noexcept;
[[nodiscard]] const char* MetricQualityName(MetricQuality value) noexcept;
[[nodiscard]] const char* MetricRetentionClassName(MetricRetentionClass value) noexcept;
[[nodiscard]] MetricError ValidateMetricEnvelope(const MetricEnvelope& metric) noexcept;

} // namespace sovereign::observability
