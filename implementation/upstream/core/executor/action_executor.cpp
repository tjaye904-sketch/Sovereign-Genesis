#include "action_executor.hpp"

#include <chrono>
#include <utility>

namespace sovereign::executor
{

ActionExecutor::ActionExecutor(
    sovereign::cognitive::CognitiveService& cognitive,
    const sovereign::policy::PolicyEngine* policy,
    std::shared_ptr<sovereign::observability::MetricStore> metrics,
    std::string metric_scope_id)
    : cognitive_(cognitive)
    , policy_(policy)
    , metrics_(std::move(metrics))
    , metric_scope_id_(metric_scope_id.empty() ? "local" : std::move(metric_scope_id))
{
}

void ActionExecutor::PublishMetric(
    const std::string& metric_id,
    sovereign::observability::MetricCategory category,
    sovereign::observability::MetricKind kind,
    double value,
    const std::string& unit,
    const std::string& provenance_ref) const noexcept
{
    if (!metrics_)
        return;

    try
    {
        sovereign::observability::MetricEnvelope metric;
        metric.metric_id = metric_id;
        metric.category = category;
        metric.kind = kind;
        metric.value = value;
        metric.unit = unit;
        metric.source_id = "action_executor";
        metric.source_version = "1";
        metric.provenance_ref = provenance_ref;
        metric.scope_type = sovereign::observability::MetricScopeType::System;
        metric.scope_id = metric_scope_id_;
        metric.timestamp_unix_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        metric.confidence = 1.0;
        metric.quality = sovereign::observability::MetricQuality::Measured;
        metric.retention = sovereign::observability::MetricRetentionClass::Transient;
        (void)metrics_->Publish(std::move(metric));
    }
    catch (...)
    {
        // Execution telemetry must not alter governance or handler outcomes.
    }
}

void ActionExecutor::RegisterHandler(const std::string& action, ActionHandler handler)
{
    handlers_.emplace_back(action, std::move(handler));
}

Result<ExecutionRecord> ActionExecutor::Execute(
    const std::string& action,
    const std::array<std::uint8_t, 16>& governance_decision_id,
    const std::vector<std::string>& actor_roles)
{
    const auto started = std::chrono::steady_clock::now();
    Result<ExecutionRecord> result = [&]() -> Result<ExecutionRecord> {
        Result<ExecutionRecord> current;
        if (action.empty())
        {
            current.error = ExecutorError::InvalidArgument;
            return current;
        }

        auto gate = cognitive_.AssertApproved(governance_decision_id);
        if (!gate.Ok())
        {
            current.error = ExecutorError::NotApproved;
            return current;
        }

        if (policy_ != nullptr && !actor_roles.empty())
        {
            sovereign::PrincipalId dummy{};
            auto pol = policy_->Evaluate(dummy, actor_roles, action);
            if (!pol.Ok() || pol.value.effect != sovereign::policy::PolicyEffect::Allow)
            {
                current.error = ExecutorError::PolicyDenied;
                return current;
            }
        }

        ActionHandler* handler = nullptr;
        for (auto& [name, fn] : handlers_)
        {
            if (name == action)
            {
                handler = &fn;
                break;
            }
        }
        if (handler == nullptr)
        {
            current.error = ExecutorError::UnknownAction;
            return current;
        }

        auto outcome = (*handler)(action);
        ExecutionRecord rec;
        rec.action = action;
        rec.governance_decision_id = governance_decision_id;
        rec.executed_unix_seconds = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count());
        if (!outcome.Ok())
        {
            rec.succeeded = false;
            rec.detail = "handler failed";
            history_.push_back(rec);
            current.error = ExecutorError::HandlerFailed;
            current.value = rec;
            return current;
        }
        rec.succeeded = true;
        rec.detail = outcome.value;
        history_.push_back(rec);
        current.value = rec;
        return current;
    }();

    PublishMetric(
        "execution.attempts",
        sovereign::observability::MetricCategory::Execution,
        sovereign::observability::MetricKind::Counter,
        1.0, "count", "action_executor.execute");
    if (result.Ok())
        PublishMetric(
            "execution.successes",
            sovereign::observability::MetricCategory::Execution,
            sovereign::observability::MetricKind::Counter,
            1.0, "count", "action_executor.execute");
    else if (result.error == ExecutorError::NotApproved ||
             result.error == ExecutorError::PolicyDenied)
        PublishMetric(
            "execution.denied",
            sovereign::observability::MetricCategory::Error,
            sovereign::observability::MetricKind::Counter,
            1.0, "count", "action_executor.execute");
    else
        PublishMetric(
            "execution.errors",
            sovereign::observability::MetricCategory::Error,
            sovereign::observability::MetricKind::Counter,
            1.0, "count", "action_executor.execute");

    PublishMetric(
        "execution.duration_ms",
        sovereign::observability::MetricCategory::Latency,
        sovereign::observability::MetricKind::Duration,
        static_cast<double>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - started).count()) / 1000.0,
        "ms", "action_executor.execute");
    return result;
}

VerificationReceipt ActionExecutor::VerifyOutcome(
    const std::string& action,
    const std::string& check_kind,
    const std::string& expected_token,
    const std::string& observed_output)
{
    VerificationReceipt rec;
    rec.action = action;
    rec.check_kind = check_kind.empty() ? "non_empty_output" : check_kind;
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : observed_output) { h ^= c; h *= 1099511628211ULL; }
    std::string hex(16, '0');
    std::snprintf(hex.data(), hex.size() + 1, "%016llx", static_cast<unsigned long long>(h));
    rec.evidence_hash = hex;
    if (observed_output.empty())
    {
        rec.verified = false;
        rec.observed_detail = "empty_observed_output";
        return rec;
    }
    if (!expected_token.empty() && observed_output.find(expected_token) == std::string::npos)
    {
        rec.verified = false;
        rec.observed_detail = "missing_expected_token:" + expected_token;
        return rec;
    }
    rec.verified = true;
    rec.observed_detail = observed_output;
    return rec;
}

} // namespace sovereign::executor
