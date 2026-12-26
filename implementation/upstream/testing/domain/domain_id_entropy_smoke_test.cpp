#include "agent_scheduler.hpp"
#include "cognitive_service.hpp"
#include "curiosity_engine.hpp"
#include "decision_engine.hpp"
#include "initiative.hpp"
#include "orchestration_engine.hpp"
#include "personal_context.hpp"
#include "planning_engine.hpp"
#include "reasoning_engine.hpp"
#include "reflection_engine.hpp"
#include "goals_service.hpp"
#include "governance_service.hpp"
#include "memory_engine.hpp"
#include "semantic_store.hpp"
#include "test_require.hpp"

#include <filesystem>
#include <iostream>
#include <string>
#include <unistd.h>

namespace
{
int FailEntropy(unsigned char*, int)
{
    return 0;
}
}

int main()
{
    using namespace sovereign;
    const auto root = std::filesystem::temp_directory_path() /
        ("sovereign-domain-id-entropy-" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    PrincipalId owner{};
    owner.bytes[0] = 0x42;

    // Persistent agent schedule IDs fail closed and do not append a job.
    agent::AgentScheduler scheduler(&FailEntropy);
    REQUIRE(scheduler.Open(root / "agent") == agent::AgentError::Ok);
    agent::ScheduledJob job;
    job.name = "daily";
    const auto scheduled = scheduler.Add(job);
    REQUIRE(scheduled.error == agent::AgentError::EntropyUnavailable);
    const auto jobs = scheduler.List();
    REQUIRE(jobs.Ok() && jobs.value.empty());

    // Long-lived goal identifiers fail before the goal is persisted.
    goals::GoalsService goals(&FailEntropy);
    REQUIRE(goals.Open(root / "goals") == goals::GoalsError::Ok);
    goals::Goal goal;
    goal.owner = owner;
    goal.title = "goal";
    const auto created_goal = goals.Create(goal);
    REQUIRE(created_goal.error == goals::GoalsError::EntropyUnavailable);
    const auto all_goals = goals.ListAll();
    REQUIRE(all_goals.Ok() && all_goals.value.empty());

    // Governance decision IDs are generated before changing the decision log.
    governance::GovernanceService governance(&FailEntropy);
    REQUIRE(governance.Open(root / "governance") == governance::GovernanceError::Ok);
    const auto decision = governance.RequestDecision(
        owner, "test-action", "summary", "evidence://test");
    REQUIRE(decision.error == governance::GovernanceError::EntropyUnavailable);
    const auto pending = governance.ListPending();
    REQUIRE(pending.Ok() && pending.value.empty());

    // Memory and semantic records remain absent if ID entropy is unavailable.
    memory::MemoryEngine memory(&FailEntropy);
    REQUIRE(memory.Open(root / "memory") == memory::MemoryError::Ok);
    memory::MemoryRecord record;
    record.author = owner;
    record.body = "durable memory";
    record.metadata.retention_class = memory::RetentionClass::Durable;
    const auto appended = memory.Append(record);
    REQUIRE(appended.error == memory::MemoryError::EntropyUnavailable);
    const auto records = memory.ListAll();
    REQUIRE(records.Ok() && records.value.empty());

    semantic::SemanticStore semantic(&FailEntropy);
    REQUIRE(semantic.Open(root / "semantic") == semantic::SemanticError::Ok);
    const auto semantic_id = semantic.Upsert("semantic text", {}, "workspace", owner);
    REQUIRE(semantic_id.error == semantic::SemanticError::EntropyUnavailable);
    const auto semantic_size = semantic.Size();
    REQUIRE(semantic_size.Ok() && semantic_size.value == 0);

    // Personal context and initiative proposals do not mutate on entropy failure.
    cognitive::PersonalContextStore personal(&FailEntropy);
    REQUIRE(personal.Open(root / "personal-context") == cognitive::PersonalContextError::Ok);
    const auto context = personal.SetManual(
        cognitive::PersonalContextCategory::Preferences, "theme", "dark", "owner");
    REQUIRE(context.error == cognitive::PersonalContextError::EntropyUnavailable);
    const auto context_entries = personal.List("owner");
    REQUIRE(context_entries.Ok() && context_entries.value.empty());

    cognitive::InitiativeManager initiative(&FailEntropy);
    REQUIRE(initiative.Open(root / "initiative"));
    const auto proposal = initiative.SubmitProposal(
        owner, "review proposal", "evidence-hash", 12U * 60U * 60U);
    REQUIRE(proposal.error == cognitive::InitiativeError::EntropyUnavailable);
    REQUIRE(initiative.List().empty());

    // The cognitive engines share the same typed AnalysisId failure contract.
    cognitive::CuriosityEngine curiosity(nullptr, &FailEntropy);
    REQUIRE(curiosity.Propose(owner, "topic", {}).error ==
            cognitive::CognitiveError::EntropyUnavailable);

    cognitive::PlanningEngine planner(nullptr, nullptr, &FailEntropy);
    REQUIRE(planner.BuildPlan(owner, "goal").error ==
            cognitive::CognitiveError::EntropyUnavailable);

    cognitive::ReasoningEngine reasoner(nullptr, &FailEntropy);
    REQUIRE(reasoner.Reason(owner, "question", {}, {}, "summary").error ==
            cognitive::CognitiveError::EntropyUnavailable);

    cognitive::ReflectionEngine reflector(nullptr, &FailEntropy);
    REQUIRE(reflector.Reflect(owner, "subject", "body").error ==
            cognitive::CognitiveError::EntropyUnavailable);

    cognitive::OrchestrationEngine orchestrator(nullptr, nullptr, &FailEntropy);
    cognitive::ExecutionPlan execution_plan;
    execution_plan.goal = "approved work";
    REQUIRE(orchestrator.BuildSequence(execution_plan).error ==
            cognitive::CognitiveError::EntropyUnavailable);

    cognitive::DecisionEngine decision_engine(&governance, &FailEntropy);
    REQUIRE(decision_engine.RecommendAction(
        owner, "action", "summary", "evidence").error ==
        cognitive::CognitiveError::EntropyUnavailable);

    cognitive::CognitiveService cognitive_service(
        governance, nullptr, nullptr, "", &FailEntropy);
    REQUIRE(cognitive_service.BuildPlan(owner, "service plan").error ==
            cognitive::CognitiveError::EntropyUnavailable);

    governance.Close();
    memory.Close();
    goals.Close();
    scheduler.Close();
    std::filesystem::remove_all(root);
    std::cout << "domain_id_entropy_smoke_test: OK\n";
    return 0;
}
