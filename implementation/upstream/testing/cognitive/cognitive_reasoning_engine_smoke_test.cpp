#include "decision_engine.hpp"
#include "governance_service.hpp"
#include "memory_engine.hpp"
#include "reasoning_engine.hpp"
#include "reflection_engine.hpp"
#include "test_require.hpp"

#include <cmath>
#include <filesystem>
#include <iostream>

int main()
{
    using namespace sovereign;
    using namespace sovereign::cognitive;
    namespace gov = sovereign::governance;

    const auto gov_dir = std::filesystem::temp_directory_path() / "sov_reasoning_engine_gov";
    const auto mem_dir = std::filesystem::temp_directory_path() / "sov_reasoning_engine_mem";
    const auto decision_dir = std::filesystem::temp_directory_path() / "sov_reasoning_engine_decisions";
    std::error_code ec;
    std::filesystem::remove_all(gov_dir, ec);
    std::filesystem::remove_all(mem_dir, ec);
    std::filesystem::remove_all(decision_dir, ec);

    gov::GovernanceService governance;
    REQUIRE(governance.Open(gov_dir) == gov::GovernanceError::Ok);

    memory::MemoryEngine memory;
    REQUIRE(memory.Open(mem_dir) == memory::MemoryError::Ok);

    ReasoningEngine reasoning(&memory);
    PrincipalId user{};
    user.bytes[0] = 7;

    auto reason = reasoning.Reason(
        user,
        "Should we ship this change now?",
        {"all tests are green", "the fix is narrow"},
        {"canary still pending", "owner may be unavailable"},
        "Ship only after canary and owner signoff.");
    REQUIRE(reason.Ok());
    REQUIRE(reason.value.question.find("ship") != std::string::npos);
    REQUIRE(!reason.value.summary.empty());

    DecisionEngine decisions(&governance);
    REQUIRE(decisions.Open(decision_dir).Ok());

    auto unknown = decisions.Estimate("deploy", "canary-ready");
    REQUIRE(unknown.Ok());
    REQUIRE(unknown.value.successes == 0);
    REQUIRE(unknown.value.failures == 0);
    REQUIRE(unknown.value.probability == 0.5);
    REQUIRE(unknown.value.confidence == 0.0);
    REQUIRE(unknown.value.uncertainty == 1.0);
    REQUIRE(unknown.value.evidence_refs.empty());

    REQUIRE(decisions.RecordOutcome(
        "deploy", "canary-ready", true, "ev://deploy/success-1").Ok());
    REQUIRE(decisions.RecordOutcome(
        "deploy", "canary-ready", true, "ev://deploy/success-2").Ok());
    REQUIRE(decisions.RecordOutcome(
        "deploy", "canary-ready", false, "ev://deploy/failure-1").Ok());
    auto estimate = decisions.Estimate("deploy", "canary-ready");
    REQUIRE(estimate.Ok());
    REQUIRE(estimate.value.successes == 2);
    REQUIRE(estimate.value.failures == 1);
    REQUIRE(std::abs(estimate.value.probability - 0.6) < 1e-9);
    REQUIRE(std::abs(estimate.value.confidence - 0.6) < 1e-9);
    REQUIRE(std::abs(estimate.value.uncertainty - 0.4) < 1e-9);
    REQUIRE(estimate.value.evidence_refs.size() == 3);
    REQUIRE(estimate.value.evidence_refs[0] == "ev://deploy/success-1");
    REQUIRE(estimate.value.evidence_refs[2] == "ev://deploy/failure-1");

    auto rec = decisions.RecommendAction(
        user,
        "deploy",
        "Ship after canary and owner signoff",
        "ev://reasoning/ship-canary");
    REQUIRE(rec.Ok());
    REQUIRE(rec.value.submitted_to_governance);

    auto gate = decisions.AssertApproved(rec.value.governance_decision_id);
    REQUIRE(gate.error == CognitiveError::NotApproved);
    REQUIRE(decisions.Estimate("deploy", "canary-ready").value.probability > 0.5);
    REQUIRE(decisions.AssertApproved(rec.value.governance_decision_id).error ==
            CognitiveError::NotApproved);

    gov::PrincipalId owner{};
    owner.bytes[0] = 1;
    gov::DecisionId did{};
    did.bytes = rec.value.governance_decision_id;
    REQUIRE(governance.Approve(owner, true, did, "owner signoff").Ok());
    REQUIRE(decisions.AssertApproved(rec.value.governance_decision_id).Ok());

    REQUIRE(decisions.Close().Ok());
    DecisionEngine reopened_decisions(&governance);
    REQUIRE(reopened_decisions.Open(decision_dir).Ok());
    auto persisted = reopened_decisions.Estimate("deploy", "canary-ready");
    REQUIRE(persisted.Ok());
    REQUIRE(persisted.value.successes == 2);
    REQUIRE(persisted.value.failures == 1);
    REQUIRE(std::abs(persisted.value.probability - 0.6) < 1e-9);
    REQUIRE(std::abs(persisted.value.confidence - 0.6) < 1e-9);
    REQUIRE(std::abs(persisted.value.uncertainty - 0.4) < 1e-9);
    REQUIRE(persisted.value.evidence_refs == estimate.value.evidence_refs);
    REQUIRE(reopened_decisions.AssertApproved(rec.value.governance_decision_id).Ok());

    ReflectionEngine reflections(&memory);
    auto note = reflections.Reflect(
        user,
        "decision-review",
        "The narrow fix is acceptable, but the deployment must wait for the canary window.");
    REQUIRE(note.Ok());
    REQUIRE(note.value.subject == "decision-review");

    governance.Close();
    memory.Close();
    reopened_decisions.Close();
    std::filesystem::remove_all(gov_dir, ec);
    std::filesystem::remove_all(mem_dir, ec);
    std::filesystem::remove_all(decision_dir, ec);
    std::cout << "cognitive_reasoning_engine_smoke_test: OK\n";
    return 0;
}
