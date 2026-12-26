#pragma once

// Executes domain-allowed tools under host services.
// Tool calls never bypass Governance for consequential actions.

#include "domain_profile.hpp"
#include "memory_engine.hpp"
#include "semantic_store.hpp"
#include "../observability/metric_store.hpp"

#include <string>

namespace sovereign::domain
{

struct ToolCallRequest
{
    std::string name;
    std::string arguments_json;
};

struct ToolCallResult
{
    bool allowed{false};
    bool ok{false};
    std::string detail;
};

class DomainToolRunner
{
public:
    DomainToolRunner(
        memory::MemoryEngine& memory,
        semantic::SemanticStore& semantic,
        observability::MetricStore* metrics = nullptr,
        std::string metric_scope_id = "local");

    ToolCallResult Run(
        const DomainProfile& profile,
        const ToolCallRequest& call);

private:
    void PublishMetric(
        const std::string& metric_id,
        observability::MetricCategory category,
        observability::MetricKind kind,
        double value,
        const std::string& unit,
        const std::string& provenance_ref) const noexcept;

    memory::MemoryEngine& memory_;
    semantic::SemanticStore& semantic_;
    observability::MetricStore* metrics_{nullptr};
    std::string metric_scope_id_;
};

} // namespace sovereign::domain
