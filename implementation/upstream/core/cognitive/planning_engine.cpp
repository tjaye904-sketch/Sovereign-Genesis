#include "planning_engine.hpp"

#include <algorithm>
#include <chrono>

namespace sovereign::cognitive
{

Result<AnalysisId> PlanningEngine::NewId() const
{
    return GenerateAnalysisId(random_bytes_provider_);
}

std::uint64_t PlanningEngine::NowUnixSeconds()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

std::string PlanningEngine::NormalizeGoal(const std::string& value)
{
    std::string out = value;
    while (!out.empty() && (out.front() == ' ' || out.front() == '\n' || out.front() == '\r' || out.front() == '\t'))
        out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '\n' || out.back() == '\r' || out.back() == '\t'))
        out.pop_back();
    return out;
}

PlanningEngine::PlanningEngine(
    sovereign::governance::GovernanceService* governance,
    sovereign::memory::MemoryEngine* memory,
    common::SecureRandomBytesProvider provider)
    : governance_(governance)
    , memory_(memory)
    , random_bytes_provider_(provider)
{
}

void PlanningEngine::EnrichPlanWithModel(ExecutionPlan& plan) const
{
    // This engine creates deterministic heuristic plans only. Model-backed
    // enrichment is performed by CognitiveService after explicit model selection.
    plan.enrichment_status = "heuristic";
    if (plan.goal.size() > 120)
    {
        plan.confidence = 0.58;
        plan.uncertainty_notes = "Goal is broad; consider narrowing scope before execution.";
        return;
    }
    plan.confidence = 0.81;
    plan.uncertainty_notes = "Plan is heuristic but governance-gated; execution still requires approval.";
}

Result<ExecutionPlan> PlanningEngine::BuildPlan(
    const PrincipalId& requester,
    const std::string& goal)
{
    Result<ExecutionPlan> result;
    const std::string normalized = NormalizeGoal(goal);
    if (normalized.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    auto generated_id = NewId();
    if (!generated_id.Ok())
    {
        result.error = generated_id.error;
        return result;
    }
    ExecutionPlan plan;
    plan.id = generated_id.value;
    plan.requester = requester;
    plan.goal = normalized;
    plan.created_unix_seconds = NowUnixSeconds();

    PlanStep inspect;
    inspect.action = "inspect";
    inspect.detail = "Review current state, constraints, and any relevant memory for: " + normalized;
    plan.steps.push_back(inspect);

    PlanStep policy;
    policy.action = "policy-dry-run";
    policy.detail = "Evaluate expected actions against governance and policy before execution.";
    plan.steps.push_back(policy);

    PlanStep recommend;
    recommend.action = "recommend";
    recommend.detail = "Submit a governance decision for the proposed action path.";
    recommend.requires_governance = true;
    plan.steps.push_back(recommend);

    PlanStep execute;
    execute.action = "execute";
    execute.detail = "Execute only after the decision is approved and the action remains in scope.";
    execute.requires_governance = true;
    plan.steps.push_back(execute);

    if (plan.steps.size() >= 4)
    {
        plan.confidence = 0.74;
    }

    EnrichPlanWithModel(plan);

    if (memory_ != nullptr)
    {
        sovereign::memory::MemoryRecord rec;
        rec.author = requester;
        rec.tags = {"cognitive", "planning"};
        rec.body = "goal:" + plan.goal + "|confidence=" + std::to_string(plan.confidence);
        rec.importance = 0.75;
        rec.created_unix_seconds = plan.created_unix_seconds;
        static_cast<void>(memory_->Append(rec));
    }

    if (governance_ != nullptr)
    {
        plan.enrichment_status = "governance_gated";
    }

    result.value = plan;
    return result;
}

} // namespace sovereign::cognitive
