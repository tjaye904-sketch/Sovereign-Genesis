#pragma once

#include "cognitive_types.hpp"
#include "governance_service.hpp"
#include "memory_engine.hpp"

#include <string>
#include <vector>

namespace sovereign::cognitive
{

class PlanningEngine
{
public:
    explicit PlanningEngine(
        sovereign::governance::GovernanceService* governance = nullptr,
        sovereign::memory::MemoryEngine* memory = nullptr,
        common::SecureRandomBytesProvider provider = nullptr);

    Result<ExecutionPlan> BuildPlan(
        const PrincipalId& requester,
        const std::string& goal);

private:
    Result<AnalysisId> NewId() const;
    static std::uint64_t NowUnixSeconds();
    static std::string NormalizeGoal(const std::string& value);
    void EnrichPlanWithModel(ExecutionPlan& plan) const;

    sovereign::governance::GovernanceService* governance_;
    sovereign::memory::MemoryEngine* memory_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
};

} // namespace sovereign::cognitive
