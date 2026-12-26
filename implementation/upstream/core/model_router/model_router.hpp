#pragma once

#include "ollama_client.hpp"
#include "../observability/metric_store.hpp"

#include <map>
#include <memory>
#include <string>

namespace sovereign::model_router
{

class ModelRouter
{
public:
    explicit ModelRouter(
        std::string ollama_base = "http://127.0.0.1:11434",
        std::shared_ptr<observability::MetricStore> metrics = {},
        std::string metric_scope_id = "local");

    Result<bool> Health() const;
    Result<std::vector<ModelInfo>> ListModels() const;
    Result<ChatResponse> Chat(const ChatRequest& request) const;

    void BindRoute(const std::string& scope, const std::string& model);
    std::string ResolveModel(const std::string& scope,
                             const std::string& fallback_model) const;
    const std::map<std::string, std::string>& Routes() const noexcept
    {
        return routes_;
    }

private:
    void PublishMetric(
        const std::string& metric_id,
        observability::MetricCategory category,
        observability::MetricKind kind,
        double value,
        const std::string& unit,
        observability::MetricScopeType scope_type,
        const std::string& scope_id,
        const std::string& provenance_ref) const noexcept;

    OllamaClient client_;
    std::map<std::string, std::string> routes_;
    std::shared_ptr<observability::MetricStore> metrics_;
    std::string metric_scope_id_;
};

} // namespace sovereign::model_router
