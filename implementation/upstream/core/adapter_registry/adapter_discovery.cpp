#include "adapter_registry.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace sovereign::adapter_registry
{
namespace
{

AdapterError Error(AdapterErrorCode code, const char* detail)
{
    return AdapterError{code, adapters::AdapterDispatchState::NotDispatched, false, detail};
}

bool HasScope(const AdapterDescriptor& descriptor, const AdapterScope& scope)
{
    return std::find(descriptor.scopes.begin(), descriptor.scopes.end(), scope) !=
        descriptor.scopes.end();
}

bool HasOperation(const AdapterDescriptor& descriptor, const std::string& operation_id)
{
    return std::any_of(descriptor.operations.begin(), descriptor.operations.end(),
        [&](const adapters::AdapterOperationContract& operation) {
            return operation.operation_id == operation_id;
        });
}

} // namespace

bool AdapterProviderCatalog::Register(std::shared_ptr<AdapterProvider> provider)
{
    if (!provider)
        return false;

    std::string adapter_id;
    try
    {
        const auto descriptor = provider->Describe();
        if (descriptor.adapter_id.empty() || descriptor.adapter_id.size() > 128 ||
            provider->Kind() != descriptor.kind)
            return false;
        adapter_id = descriptor.adapter_id;
    }
    catch (...)
    {
        return false;
    }

    std::lock_guard lock(mutex_);
    const auto duplicate = std::find_if(providers_.begin(), providers_.end(),
        [&](const Entry& entry) { return entry.adapter_id == adapter_id; });
    if (duplicate != providers_.end())
        return false;
    providers_.push_back(Entry{std::move(adapter_id), std::move(provider)});
    return true;
}

bool AdapterProviderCatalog::Unregister(const std::string& adapter_id)
{
    if (adapter_id.empty())
        return false;
    std::lock_guard lock(mutex_);
    const auto found = std::find_if(providers_.begin(), providers_.end(),
        [&](const Entry& entry) { return entry.adapter_id == adapter_id; });
    if (found == providers_.end())
        return false;
    providers_.erase(found);
    return true;
}

void AdapterProviderCatalog::Clear() noexcept
{
    std::lock_guard lock(mutex_);
    providers_.clear();
}

std::vector<std::shared_ptr<AdapterProvider>> AdapterProviderCatalog::Snapshot() const
{
    std::lock_guard lock(mutex_);
    std::vector<std::shared_ptr<AdapterProvider>> result;
    result.reserve(providers_.size());
    for (const auto& entry : providers_)
        result.push_back(entry.provider);
    return result;
}

AdapterDiscoveryService::AdapterDiscoveryService(
    const AdapterProviderCatalog& catalog,
    const adapters::AdapterTrustRegistry& trust_registry,
    std::shared_ptr<observability::MetricStore> metrics,
    std::string metric_scope_id)
    : catalog_(catalog)
    , trust_registry_(trust_registry)
    , metrics_(std::move(metrics))
    , metric_scope_id_(metric_scope_id.empty() ? "local" : std::move(metric_scope_id))
{
}

void AdapterDiscoveryService::PublishMetric(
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
        metric.source_id = "adapter_registry.discovery";
        metric.source_version = "1";
        metric.provenance_ref = provenance_ref;
        metric.scope_type = scope_type;
        metric.scope_id = scope_id.empty() ? metric_scope_id_ : scope_id;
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
        // Discovery is descriptive; telemetry must not affect eligibility or selection.
    }
}

std::vector<AdapterDiscoveryCandidate> AdapterDiscoveryService::Discover(
    const AdapterDiscoveryQuery& query,
    std::uint64_t now_unix_seconds,
    bool allow_test_only) const
{
    const auto started = std::chrono::steady_clock::now();
    std::vector<AdapterDiscoveryCandidate> candidates;
    if (query.operation_id.empty() || query.scope.principal_id.empty() ||
        query.scope.resource_type.empty() || query.scope.resource_id.empty() ||
        query.scope.access_scope.empty() || now_unix_seconds == 0)
        return candidates;

    for (const auto& provider : catalog_.Snapshot())
    {
        AdapterDiscoveryCandidate candidate;
        candidate.provider = provider;
        try
        {
            candidate.descriptor = provider->Describe();
            candidate.health = provider->Health();
            if (provider->Kind() != query.kind ||
                candidate.descriptor.kind != query.kind)
                continue;
        }
        catch (...)
        {
            candidate.reason = Error(AdapterErrorCode::ProviderFailure,
                "provider threw while reporting descriptor or health");
            candidates.push_back(std::move(candidate));
            continue;
        }

        if (candidate.descriptor.adapter_id.empty())
        {
            candidate.reason = Error(AdapterErrorCode::InvalidDescriptor,
                "provider descriptor has no stable adapter identity");
            candidates.push_back(std::move(candidate));
            continue;
        }

        if (!HasOperation(candidate.descriptor, query.operation_id))
        {
            candidate.reason = Error(AdapterErrorCode::UnsupportedOperation,
                "provider does not declare the requested operation");
            candidates.push_back(std::move(candidate));
            continue;
        }

        if (!HasScope(candidate.descriptor, query.scope))
        {
            candidate.reason = Error(AdapterErrorCode::ScopeMismatch,
                "provider does not declare the exact requested principal/resource scope");
            candidates.push_back(std::move(candidate));
            continue;
        }

        const auto trust = trust_registry_.Resolve(candidate.descriptor.adapter_id);
        if (!trust)
        {
            candidate.reason = trust.error();
            candidates.push_back(std::move(candidate));
            continue;
        }
        candidate.trust = *trust;

        const auto conformance = adapters::ValidateAdapterConformance(
            candidate.descriptor, candidate.health, provider->Kind(),
            candidate.trust, now_unix_seconds, allow_test_only);
        if (!conformance.conformant)
        {
            candidate.reason = conformance.errors.empty()
                ? Error(AdapterErrorCode::Unavailable,
                    "provider failed conformance without a diagnostic")
                : conformance.errors.front();
            candidates.push_back(std::move(candidate));
            continue;
        }

        candidate.eligible = true;
        candidate.reason = Error(AdapterErrorCode::Ok, "");
        candidates.push_back(std::move(candidate));
    }

    std::sort(candidates.begin(), candidates.end(),
        [](const AdapterDiscoveryCandidate& left,
           const AdapterDiscoveryCandidate& right) {
            return left.descriptor.adapter_id < right.descriptor.adapter_id;
        });

    std::size_t eligible_count = 0;
    for (const auto& candidate : candidates)
    {
        if (candidate.eligible)
            ++eligible_count;
        if (!candidate.descriptor.adapter_id.empty())
            PublishMetric(
                "adapter.discovery.provider_eligible",
                observability::MetricCategory::Adapter,
                observability::MetricKind::State,
                candidate.eligible ? 1.0 : 0.0,
                "boolean", observability::MetricScopeType::Adapter,
                candidate.descriptor.adapter_id, "adapter.discovery");
    }
    PublishMetric(
        "adapter.discovery.candidate_count",
        observability::MetricCategory::Adapter,
        observability::MetricKind::Gauge,
        static_cast<double>(candidates.size()),
        "providers", observability::MetricScopeType::System,
        metric_scope_id_, "adapter.discovery");
    PublishMetric(
        "adapter.discovery.eligible_count",
        observability::MetricCategory::Adapter,
        observability::MetricKind::Gauge,
        static_cast<double>(eligible_count),
        "providers", observability::MetricScopeType::System,
        metric_scope_id_, "adapter.discovery");
    PublishMetric(
        "adapter.discovery.latency_ms",
        observability::MetricCategory::Latency,
        observability::MetricKind::Duration,
        static_cast<double>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - started).count()) / 1000.0,
        "ms", observability::MetricScopeType::System,
        metric_scope_id_, "adapter.discovery");
    return candidates;
}

std::expected<std::shared_ptr<AdapterProvider>, AdapterError>
AdapterDiscoveryService::SelectUnique(
    const AdapterDiscoveryQuery& query,
    std::uint64_t now_unix_seconds,
    bool allow_test_only) const
{
    const auto candidates = Discover(query, now_unix_seconds, allow_test_only);
    std::shared_ptr<AdapterProvider> selected;
    std::size_t eligible_count = 0;
    for (const auto& candidate : candidates)
    {
        if (!candidate.eligible)
            continue;
        selected = candidate.provider;
        ++eligible_count;
    }

    if (eligible_count == 1)
    {
        PublishMetric(
            "adapter.selection.success",
            observability::MetricCategory::Adapter,
            observability::MetricKind::State,
            1.0, "boolean", observability::MetricScopeType::System,
            metric_scope_id_, "adapter.select_unique");
        return selected;
    }

    const auto error = eligible_count > 1
        ? Error(AdapterErrorCode::AmbiguousProvider,
            "multiple trusted, healthy providers match; explicit disambiguation is required")
        : !candidates.empty()
            ? candidates.front().reason
            : Error(AdapterErrorCode::Unavailable,
                "no provider candidate matches the requested adapter category");
    PublishMetric(
        "adapter.selection.success",
        observability::MetricCategory::Adapter,
        observability::MetricKind::State,
        0.0, "boolean", observability::MetricScopeType::System,
        metric_scope_id_, "adapter.select_unique");
    PublishMetric(
        "adapter.selection.errors",
        observability::MetricCategory::Error,
        observability::MetricKind::Counter,
        1.0, "count", observability::MetricScopeType::System,
        metric_scope_id_, "adapter.select_unique");
    return std::unexpected(error);
}

} // namespace sovereign::adapter_registry
