#include "model_router.hpp"

#include <chrono>
#include <utility>

namespace sovereign::model_router
{
namespace
{

std::uint64_t UnixMilliseconds() noexcept
{
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

double ElapsedMilliseconds(std::chrono::steady_clock::time_point start) noexcept
{
    return static_cast<double>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count()) / 1000.0;
}

} // namespace

ModelRouter::ModelRouter(
    std::string ollama_base,
    std::shared_ptr<observability::MetricStore> metrics,
    std::string metric_scope_id)
    : client_(std::move(ollama_base))
    , metrics_(std::move(metrics))
    , metric_scope_id_(metric_scope_id.empty() ? "local" : std::move(metric_scope_id))
{
}

void ModelRouter::PublishMetric(
    const std::string& metric_id,
    observability::MetricCategory category,
    observability::MetricKind kind,
    double value,
    const std::string& unit,
    observability::MetricScopeType scope_type,
    const std::string& scope_id,
    const std::string& provenance_ref) const noexcept
{
    if (!metrics_)
        return;

    try
    {
        observability::MetricEnvelope metric;
        metric.metric_id = metric_id;
        metric.category = category;
        metric.kind = kind;
        metric.value = value;
        metric.unit = unit;
        metric.source_id = "model_router.ollama";
        metric.source_version = "1";
        metric.provenance_ref = provenance_ref;
        metric.scope_type = scope_type;
        metric.scope_id = scope_id.empty() ? metric_scope_id_ : scope_id;
        metric.timestamp_unix_ms = UnixMilliseconds();
        metric.confidence = 1.0;
        metric.quality = observability::MetricQuality::Measured;
        metric.retention = observability::MetricRetentionClass::Transient;
        (void)metrics_->Publish(std::move(metric));
    }
    catch (...)
    {
        // Observability is best-effort and must never change model operation results.
    }
}

Result<bool> ModelRouter::Health() const
{
    const auto started = std::chrono::steady_clock::now();
    auto result = client_.Health();
    PublishMetric(
        "model.router.health",
        observability::MetricCategory::Health,
        observability::MetricKind::State,
        result.Ok() && result.value ? 1.0 : 0.0,
        "boolean", observability::MetricScopeType::System,
        metric_scope_id_, "ollama.health");
    if (!result.Ok())
        PublishMetric(
            "model.router.health_errors",
            observability::MetricCategory::Error,
            observability::MetricKind::Counter,
            1.0, "count", observability::MetricScopeType::System,
            metric_scope_id_, "ollama.health");
    PublishMetric(
        "model.router.health_latency_ms",
        observability::MetricCategory::Latency,
        observability::MetricKind::Duration,
        ElapsedMilliseconds(started), "ms",
        observability::MetricScopeType::System,
        metric_scope_id_, "ollama.health");
    return result;
}

Result<std::vector<ModelInfo>> ModelRouter::ListModels() const
{
    const auto started = std::chrono::steady_clock::now();
    auto result = client_.ListModels();
    if (result.Ok())
        PublishMetric(
            "model.catalog.available_count",
            observability::MetricCategory::Model,
            observability::MetricKind::Gauge,
            static_cast<double>(result.value.size()),
            "models", observability::MetricScopeType::System,
            metric_scope_id_, "ollama.model_catalog");
    else
        PublishMetric(
            "model.catalog.errors",
            observability::MetricCategory::Error,
            observability::MetricKind::Counter,
            1.0, "count", observability::MetricScopeType::System,
            metric_scope_id_, "ollama.model_catalog");
    PublishMetric(
        "model.catalog.latency_ms",
        observability::MetricCategory::Latency,
        observability::MetricKind::Duration,
        ElapsedMilliseconds(started), "ms",
        observability::MetricScopeType::System,
        metric_scope_id_, "ollama.model_catalog");
    return result;
}

Result<ChatResponse> ModelRouter::Chat(const ChatRequest& request) const
{
    const auto started = std::chrono::steady_clock::now();
    auto result = client_.Chat(request);
    const std::string model_scope = request.model.empty() ? "unknown" : request.model;

    PublishMetric(
        "model.chat.requests",
        observability::MetricCategory::Model,
        observability::MetricKind::Counter,
        1.0, "count", observability::MetricScopeType::Model,
        model_scope, "ollama.chat");
    PublishMetric(
        "model.chat.latency_ms",
        observability::MetricCategory::Latency,
        observability::MetricKind::Duration,
        ElapsedMilliseconds(started), "ms",
        observability::MetricScopeType::Model,
        model_scope, "ollama.chat");

    if (!result.Ok() || !result.value.ok)
        PublishMetric(
            "model.chat.errors",
            observability::MetricCategory::Error,
            observability::MetricKind::Counter,
            1.0, "count", observability::MetricScopeType::Model,
            model_scope, "ollama.chat");

    if (result.Ok() && result.value.ok && !result.value.tool_calls.empty())
        PublishMetric(
            "model.chat.tool_calls",
            observability::MetricCategory::Model,
            observability::MetricKind::Counter,
            static_cast<double>(result.value.tool_calls.size()),
            "calls", observability::MetricScopeType::Model,
            model_scope, "ollama.chat");

    return result;
}

void ModelRouter::BindRoute(const std::string& scope, const std::string& model)
{
    if (!scope.empty() && !model.empty())
        routes_[scope] = model;
}

std::string ModelRouter::ResolveModel(const std::string& scope,
                                      const std::string& fallback_model) const
{
    const auto it = routes_.find(scope);
    if (it != routes_.end() && !it->second.empty())
        return it->second;
    if (scope == "development" || scope == "robotics" || scope == "infrastructure")
        return fallback_model;
    if (scope == "research" || scope == "intelligence")
        return fallback_model;
    return fallback_model;
}

} // namespace sovereign::model_router
