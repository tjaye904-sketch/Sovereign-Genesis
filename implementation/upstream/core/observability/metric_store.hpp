#pragma once

#include "metric_types.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace sovereign::observability
{

struct MetricQuery
{
    std::optional<MetricCategory> category;
    std::optional<MetricKind> kind;
    std::optional<MetricRetentionClass> retention;
    std::string source_id;
    std::string scope_id;
    std::string workspace_id;
    std::string session_id;
    std::uint64_t from_unix_ms{0};
    std::uint64_t through_unix_ms{0};
};

// Bounded, in-memory-only metrics. No disk/network writes or background collectors.
// OwnerMarked records are rejected until a governance-backed retention grant
// is integrated; a caller-supplied boolean is deliberately not an authority token.
class MetricStore
{
public:
    explicit MetricStore(std::size_t capacity = 2048);

    [[nodiscard]] MetricPublishResult Publish(MetricEnvelope metric);

    [[nodiscard]] std::vector<MetricEnvelope> Snapshot(
        const MetricQuery& query = {}) const;

    [[nodiscard]] std::size_t ClearTransient() noexcept;
    [[nodiscard]] std::size_t EndSession(const std::string& session_id) noexcept;
    [[nodiscard]] std::size_t ExpireBefore(std::uint64_t timestamp_unix_ms) noexcept;
    void Clear() noexcept;

    [[nodiscard]] std::size_t Size() const noexcept;
    [[nodiscard]] std::size_t Capacity() const noexcept { return capacity_; }

private:
    [[nodiscard]] static bool Matches(
        const MetricEnvelope& metric,
        const MetricQuery& query) noexcept;

    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::deque<MetricEnvelope> records_;
    std::uint64_t next_sequence_{1};
};

} // namespace sovereign::observability
