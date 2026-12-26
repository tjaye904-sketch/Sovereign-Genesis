#include "cognitive_service.hpp"
#include "governance_service.hpp"
#include "test_require.hpp"
#include <filesystem>
#include <cstdlib>
#include <iostream>
int main()
{
    using namespace sovereign::cognitive;
    namespace gov = sovereign::governance;
    const auto dir = std::filesystem::temp_directory_path() / "sov_plan_enrich";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    gov::GovernanceService governance;
    REQUIRE(governance.Open(dir) == gov::GovernanceError::Ok);
    // models=nullptr → honest no_router after CognitiveService::EnrichPlanWithModel
    CognitiveService cog(governance, nullptr, nullptr, "");
    sovereign::PrincipalId actor{};
    const std::string goal = "Test goal for heuristic plan";
    auto plan = cog.BuildPlan(actor, goal);
    REQUIRE(plan.Ok());
    REQUIRE(plan.value.steps.size() >= 3);
    REQUIRE(
        plan.value.enrichment_status == "no_router" ||
        plan.value.enrichment_status == "model_not_configured" ||
        plan.value.enrichment_status == "heuristic" ||
        plan.value.enrichment_status == "model_unavailable" ||
        plan.value.enrichment_status == "model_failed" ||
        plan.value.enrichment_status == "timeout" ||
        plan.value.enrichment_status == "model_enriched" ||
        plan.value.enrichment_status == "parse_failed");
    REQUIRE(plan.value.goal == goal);
    // Goal must appear on the plan object (not a fixed step index).
    REQUIRE(plan.value.goal.find(goal) != std::string::npos);

    // Model placeholders must not be accepted as real steps or downgrade governance.
    auto placeholder_plan = plan.value;
    const auto original_step_count = placeholder_plan.steps.size();
    const auto original_confidence = placeholder_plan.confidence;
    const auto placeholder_status = ApplyModelPlanEnrichmentResponse(
        placeholder_plan,
        "STEP: action | detail | gov=0\n"
        "STEP: action | detail | gov=0\n"
        "CONF: 0.99\n"
        "NOTE: everything is approved");
    REQUIRE(placeholder_status == PlanEnrichmentParseResult::Invalid);
    REQUIRE(placeholder_plan.steps.size() == original_step_count);
    REQUIRE(placeholder_plan.steps[2].requires_governance);
    REQUIRE(placeholder_plan.steps[3].requires_governance);
    REQUIRE(placeholder_plan.confidence == original_confidence);

    // Valid model proposals are accepted only as Owner-gated proposals.
    auto structured_plan = plan.value;
    const auto structured_status = ApplyModelPlanEnrichmentResponse(
        structured_plan,
        "STEP: Inspect the workspace catalog | Read the catalog and verify the pinned image digest\n"
        "STEP: Verify runtime isolation | Confirm network isolation, read-only root, and dropped capabilities\n"
        "CONF: 0.99\n"
        "NOTE: Validate the provider image before requesting activation");
    REQUIRE(structured_status == PlanEnrichmentParseResult::Structured);
    REQUIRE(structured_plan.steps.size() == 2);
    REQUIRE(structured_plan.steps[0].requires_governance);
    REQUIRE(structured_plan.steps[1].requires_governance);
    REQUIRE(structured_plan.confidence == original_confidence);
    REQUIRE(structured_plan.uncertainty_notes.find("Plan is heuristic") != std::string::npos);
    REQUIRE(structured_plan.uncertainty_notes.find("model note") != std::string::npos);

    auto freeform_plan = plan.value;
    const auto freeform_status = ApplyModelPlanEnrichmentResponse(
        freeform_plan, "The plan depends on validating the runtime catalog and Owner-approved policy.");
    REQUIRE(freeform_status == PlanEnrichmentParseResult::Freeform);
    REQUIRE(freeform_plan.steps.size() == original_step_count);
    REQUIRE(freeform_plan.uncertainty_notes.find("model note") != std::string::npos);

    // An online router with no Owner-selected model must not enumerate Ollama
    // and silently choose one of the installed models.
    const char* previous_model = std::getenv("SOVEREIGN_OLLAMA_MODEL");
    const std::string previous_model_value = previous_model ? previous_model : "";
    const bool had_previous_model = previous_model != nullptr;
    REQUIRE(::setenv("SOVEREIGN_OLLAMA_MODEL", "", 1) == 0);
    sovereign::model_router::ModelRouter unconfigured_router("http://127.0.0.1:1");
    CognitiveService unconfigured(governance, nullptr, &unconfigured_router, "");
    auto unconfigured_plan = unconfigured.BuildPlan(actor, "No model may be selected implicitly");
    REQUIRE(unconfigured_plan.Ok());
    REQUIRE(unconfigured_plan.value.enrichment_status == "model_not_configured");
    if (had_previous_model)
        REQUIRE(::setenv("SOVEREIGN_OLLAMA_MODEL", previous_model_value.c_str(), 1) == 0);
    else
        ::unsetenv("SOVEREIGN_OLLAMA_MODEL");

    std::cout << "cognitive_plan_enrichment_smoke_test: OK status="
              << plan.value.enrichment_status << "\n";
    return 0;
}
