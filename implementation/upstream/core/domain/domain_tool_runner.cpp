#include "domain_tool_runner.hpp"

#include <chrono>
#include <utility>

namespace sovereign::domain
{

DomainToolRunner::DomainToolRunner(
    memory::MemoryEngine& memory,
    semantic::SemanticStore& semantic,
    observability::MetricStore* metrics,
    std::string metric_scope_id)
    : memory_(memory)
    , semantic_(semantic)
    , metrics_(metrics)
    , metric_scope_id_(metric_scope_id.empty() ? "local" : std::move(metric_scope_id))
{
}

void DomainToolRunner::PublishMetric(
    const std::string& metric_id,
    observability::MetricCategory category,
    observability::MetricKind kind,
    double value,
    const std::string& unit,
    const std::string& provenance_ref) const noexcept
{
    if (metrics_ == nullptr)
        return;

    try
    {
        observability::MetricEnvelope metric;
        metric.metric_id = metric_id;
        metric.category = category;
        metric.kind = kind;
        metric.value = value;
        metric.unit = unit;
        metric.source_id = "domain_tool_runner";
        metric.source_version = "1";
        metric.provenance_ref = provenance_ref;
        metric.scope_type = observability::MetricScopeType::System;
        metric.scope_id = metric_scope_id_;
        metric.timestamp_unix_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        metric.confidence = 1.0;
        metric.quality = observability::MetricQuality::Measured;
        metric.retention = observability::MetricRetentionClass::Transient;
        (void)metrics_->Publish(std::move(metric));
    }
    catch (...)
    {
        // Tool telemetry is aggregate-only and must never change tool results.
    }
}

ToolCallResult DomainToolRunner::Run(
    const DomainProfile& profile,
    const ToolCallRequest& call)
{
    const auto started = std::chrono::steady_clock::now();
    ToolCallResult result = [&]() -> ToolCallResult {
        ToolCallResult r;
        if (!ToolAllowed(profile, call.name))
        {
            r.allowed = false;
            r.ok = false;
            r.detail = "tool not allowed in domain " + profile.name;
            return r;
        }
        r.allowed = true;

        if (call.name == "record_memory")
        {
            memory::MemoryRecord rec;
            rec.tags = {"domain", profile.name, "tool"};
            rec.metadata.workspace = profile.name;
            rec.body =
                call.arguments_json.empty() ? "(empty)" : call.arguments_json;
            auto app = memory_.Append(rec);
            if (!app.Ok())
            {
                r.ok = false;
                r.detail = "memory_failed";
                return r;
            }
            const auto indexed = semantic_.Upsert(rec.body, rec.tags, profile.name);
            r.ok = indexed.Ok();
            r.detail = r.ok ? "memory_recorded_and_workspace_indexed"
                             : "memory_recorded_semantic_index_failed";
            return r;
        }

        if (call.name == "semantic_query")
        {
            const std::string q =
                call.arguments_json.empty() ? profile.name : call.arguments_json;
            auto qres = semantic_.Query(q, profile.name, 3);
            if (!qres.Ok())
            {
                r.ok = false;
                r.detail = "semantic_query_failed";
                return r;
            }
            r.ok = true;
            r.detail = "hits=" + std::to_string(qres.value.size());
            for (const auto& s : qres.value)
            {
                r.detail += "\\n";
                r.detail += std::to_string(s.score) + " " + s.record.text;
            }
            return r;
        }

        if (call.name == "archive_store" || call.name == "code_search" ||
            call.name == "run_tests")
        {
            r.ok = false;
            r.detail = "not_implemented:" + call.name;
            return r;
        }

        r.ok = false;
        r.detail = "unknown tool";
        return r;
    }();

    PublishMetric(
        "tool.calls", observability::MetricCategory::Tool,
        observability::MetricKind::Counter, 1.0, "count", "domain_tool.run");
    if (!result.allowed)
        PublishMetric(
            "tool.denied", observability::MetricCategory::Error,
            observability::MetricKind::Counter, 1.0, "count", "domain_tool.run");
    else if (result.ok)
        PublishMetric(
            "tool.successes", observability::MetricCategory::Tool,
            observability::MetricKind::Counter, 1.0, "count", "domain_tool.run");
    else
        PublishMetric(
            "tool.errors", observability::MetricCategory::Error,
            observability::MetricKind::Counter, 1.0, "count", "domain_tool.run");

    PublishMetric(
        "tool.duration_ms", observability::MetricCategory::Latency,
        observability::MetricKind::Duration,
        static_cast<double>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - started).count()) / 1000.0,
        "ms", "domain_tool.run");
    return result;
}

} // namespace sovereign::domain
