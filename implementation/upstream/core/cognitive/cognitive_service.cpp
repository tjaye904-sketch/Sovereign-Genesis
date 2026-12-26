#include "cognitive_service.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string_view>

namespace sovereign::cognitive
{

namespace
{
std::string TrimPlanField(std::string value)
{
    const auto first = value.find_first_not_of(" \t\r\n*-");
    if (first == std::string::npos)
        return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::string NormalizePlanField(std::string_view value)
{
    std::string normalized;
    bool pending_space = false;
    for (const unsigned char ch : value)
    {
        if (std::isalnum(ch))
        {
            if (pending_space && !normalized.empty())
                normalized.push_back(' ');
            normalized.push_back(static_cast<char>(std::tolower(ch)));
            pending_space = false;
        }
        else
        {
            pending_space = true;
        }
    }
    return normalized;
}

bool IsPlanPlaceholder(std::string_view value)
{
    const auto normalized = NormalizePlanField(value);
    return normalized.empty() ||
        normalized == "action" ||
        normalized == "detail" ||
        normalized == "step" ||
        normalized == "specific action" ||
        normalized == "specific action phrase" ||
        normalized == "concrete detail" ||
        normalized == "concrete action detail" ||
        normalized == "todo" ||
        normalized == "tbd" ||
        normalized == "none" ||
        normalized == "n a" ||
        normalized == "unknown";
}

void AppendModelPlanNote(ExecutionPlan& plan, std::string note)
{
    note = TrimPlanField(std::move(note));
    if (note.empty())
        return;
    constexpr std::size_t max_note_size = 240;
    if (note.size() > max_note_size)
        note.resize(max_note_size);
    if (plan.uncertainty_notes.empty())
        plan.uncertainty_notes = "Model note: " + note;
    else
        plan.uncertainty_notes += " [model note: " + note + "]";
}
} // namespace

PlanEnrichmentParseResult ApplyModelPlanEnrichmentResponse(
    ExecutionPlan& plan, std::string_view response)
{
    std::vector<PlanStep> parsed_steps;
    std::optional<double> model_confidence;
    std::string model_note;
    bool saw_step_line = false;
    bool invalid_step = false;

    for (std::size_t offset = 0; offset < response.size();)
    {
        const auto newline = response.find('\n', offset);
        auto line = TrimPlanField(std::string(response.substr(
            offset, newline == std::string_view::npos ? response.size() - offset : newline - offset)));
        offset = newline == std::string_view::npos ? response.size() : newline + 1;
        if (line.empty())
            continue;

        const auto normalized_line = NormalizePlanField(line);
        if (line.rfind("STEP:", 0) == 0 || line.rfind("step:", 0) == 0)
        {
            saw_step_line = true;
            const auto body = TrimPlanField(line.substr(5));
            const auto separator = body.find('|');
            if (separator == std::string::npos || body.find('|', separator + 1) != std::string::npos)
            {
                invalid_step = true;
                continue;
            }

            PlanStep step;
            step.action = TrimPlanField(body.substr(0, separator));
            step.detail = TrimPlanField(body.substr(separator + 1));
            if (IsPlanPlaceholder(step.action) || IsPlanPlaceholder(step.detail) ||
                step.action.size() < 3 || step.detail.size() < 8)
            {
                invalid_step = true;
                continue;
            }

            // Model output is proposal-only. It cannot assign or downgrade
            // governance; every model-authored step requires Owner review.
            step.requires_governance = true;
            parsed_steps.push_back(std::move(step));
        }
        else if (line.rfind("CONF:", 0) == 0 || line.rfind("conf:", 0) == 0)
        {
            const auto value = TrimPlanField(line.substr(5));
            try
            {
                std::size_t consumed = 0;
                const auto parsed = std::stod(value, &consumed);
                if (consumed == value.size() && std::isfinite(parsed))
                    model_confidence = std::clamp(parsed, 0.0, 1.0);
            }
            catch (...)
            {
            }
        }
        else if (line.rfind("NOTE:", 0) == 0 || line.rfind("note:", 0) == 0)
        {
            model_note = TrimPlanField(line.substr(5));
        }
        else if (!saw_step_line && model_note.empty() && !normalized_line.empty())
        {
            model_note = line;
        }
    }

    if (saw_step_line)
    {
        if (invalid_step || parsed_steps.size() < 2 || parsed_steps.size() > 5)
            return PlanEnrichmentParseResult::Invalid;

        plan.steps = std::move(parsed_steps);
        if (model_confidence && *model_confidence < plan.confidence)
            plan.confidence = *model_confidence;
        AppendModelPlanNote(plan, std::move(model_note));
        return PlanEnrichmentParseResult::Structured;
    }

    if (model_confidence && *model_confidence < plan.confidence)
        plan.confidence = *model_confidence;
    AppendModelPlanNote(plan, std::move(model_note));
    return PlanEnrichmentParseResult::Freeform;
}

std::uint64_t CognitiveService::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

CognitiveService::CognitiveService(
    sovereign::governance::GovernanceService& governance,
    sovereign::memory::MemoryEngine* memory,
    sovereign::model_router::ModelRouter* models,
    std::string default_model,
    common::SecureRandomBytesProvider provider)
    : governance_(governance)
    , memory_(memory)
    , curiosity_engine_(memory, provider)
    , reasoning_engine_(memory, provider)
    , decision_engine_(&governance, provider)
    , reflection_engine_(memory, provider)
    , planning_engine_(&governance, memory, provider)
    , orchestration_engine_(&governance, memory, provider)
    , models_(models)
    , default_model_(std::move(default_model))
{
}

Result<CuriosityProposal> CognitiveService::ProposeCuriosity(
    const PrincipalId& requester,
    const std::string& topic,
    const std::vector<std::string>& questions)
{
    return curiosity_engine_.Propose(requester, topic, questions);
}

Result<ReasoningResult> CognitiveService::Reason(
    const PrincipalId& requester,
    const std::string& question,
    const std::vector<std::string>& points_for,
    const std::vector<std::string>& points_against,
    const std::string& summary)
{
    return reasoning_engine_.Reason(requester, question, points_for, points_against, summary);
}

Result<DecisionRecommendation> CognitiveService::RecommendAction(
    const PrincipalId& requester,
    const std::string& action,
    const std::string& summary,
    const std::string& evidence_ref)
{
    return decision_engine_.RecommendAction(requester, action, summary, evidence_ref);
}

Result<void> CognitiveService::AssertApproved(
    const std::array<std::uint8_t, 16>& governance_decision_id) const
{
    return decision_engine_.AssertApproved(governance_decision_id);
}

Result<ReflectionNote> CognitiveService::Reflect(
    const PrincipalId& author,
    const std::string& subject,
    const std::string& body)
{
    return reflection_engine_.Reflect(author, subject, body);
}

Result<ExecutionPlan> CognitiveService::BuildPlan(
    const PrincipalId& requester,
    const std::string& goal)
{
    auto result = planning_engine_.BuildPlan(requester, goal);
    if (result.Ok())
        EnrichPlanWithModel(result.value);
    return result;
}

void CognitiveService::EnrichPlanWithModel(ExecutionPlan& plan) const
{
    if (!models_)
    {
        plan.enrichment_status = "no_router";
        return;
    }

    std::string selected_model = default_model_;
    if (const char* env = std::getenv("SOVEREIGN_OLLAMA_MODEL");
        env != nullptr && env[0] != '\0')
        selected_model = env;
    if (selected_model.empty())
    {
        plan.enrichment_status = "model_not_configured";
        plan.uncertainty_notes += " [Owner model selection required; automatic model discovery is disabled]";
        return;
    }

    auto health = models_->Health();
    if (!health.Ok() || !health.value)
    {
        plan.enrichment_status = "model_unavailable";
        plan.uncertainty_notes += " [ollama unreachable]";
        return;
    }

    const auto listed = models_->ListModels();
    if (!listed.Ok())
    {
        plan.enrichment_status = "model_unavailable";
        plan.uncertainty_notes += " [ollama model inventory unavailable]";
        return;
    }
    const bool selected_model_installed = std::any_of(
        listed.value.begin(), listed.value.end(),
        [&](const auto& model) { return model.name == selected_model; });
    if (!selected_model_installed)
    {
        plan.enrichment_status = "model_not_installed";
        plan.uncertainty_notes += " [Owner-selected model is not installed: " + selected_model + "]";
        return;
    }

    auto try_chat = [&](const std::vector<sovereign::model_router::ChatMessage>& messages,
                        int num_predict) -> sovereign::model_router::ChatResponse {
        sovereign::model_router::ChatResponse empty{};
        sovereign::model_router::ChatRequest request;
        request.model = selected_model;
        request.temperature = 0.2;
        request.num_predict = num_predict;
        request.messages = messages;
        auto response = models_->Chat(request);
        if (response.Ok() && response.value.ok && !response.value.content.empty())
            return response.value;
        return empty;
    };

    sovereign::model_router::ChatMessage prompt;
    prompt.role = "user";
    prompt.content =
        "Improve this execution plan with 2 to 5 concrete, testable steps specific to the goal. "
        "Return only STEP lines with two fields separated by one vertical bar, plus optional CONF and NOTE lines. "
        "Format example only:\n"
        "STEP: Verify workspace catalog | Confirm the pinned image digest and signature\n"
        "STEP: Validate isolation controls | Confirm network disabled, read-only root, and dropped capabilities\n"
        "CONF: 0.75\n"
        "NOTE: State the main uncertainty or missing evidence\n"
        "Do not copy the example content. Never use placeholder values such as action, detail, step, "
        "specific_action, or concrete_detail. Do not include governance flags or approval claims; if a "
        "gov field is present it is ignored. Sovereign marks every model-proposed step as requiring Owner "
        "approval. Nothing is executed by plan generation. If concrete steps cannot be proposed safely, "
        "return a NOTE line only.\n"
        "Goal: " + plan.goal + "\nCurrent heuristic steps:\n";
    for (const auto& step : plan.steps)
        prompt.content += "- " + step.action + ": " + step.detail + "\n";

    auto response = try_chat({prompt}, 320);
    if (response.content.empty())
    {
        sovereign::model_router::ChatMessage fallback;
        fallback.role = "user";
        fallback.content =
            "Return one NOTE line describing the main uncertainty or missing evidence for this goal: " +
            plan.goal;
        response = try_chat({fallback}, 120);
    }

    if (response.content.empty())
    {
        plan.enrichment_status = "model_unavailable";
        plan.uncertainty_notes += " [model chat failed]";
        return;
    }

    switch (ApplyModelPlanEnrichmentResponse(plan, response.content))
    {
        case PlanEnrichmentParseResult::Structured:
            plan.enrichment_status = "model_enriched";
            plan.uncertainty_notes += " [model-enriched structured proposal; every model step requires Owner approval]";
            break;
        case PlanEnrichmentParseResult::Freeform:
            plan.enrichment_status = "model_enriched";
            plan.uncertainty_notes += " [model-enriched freeform; heuristic steps kept]";
            break;
        case PlanEnrichmentParseResult::Invalid:
            plan.enrichment_status = "parse_failed";
            plan.uncertainty_notes += " [model response failed structured-plan validation; heuristic steps kept]";
            break;
    }
}


sovereign::governance::Result<sovereign::governance::Decision>
CognitiveService::GetGovernanceDecision(
    const sovereign::governance::DecisionId& decision_id) const
{
    return governance_.Get(decision_id);
}

Result<ExecutionSequence> CognitiveService::BuildExecutionSequence(
    const ExecutionPlan& plan)
{
    return orchestration_engine_.BuildSequence(plan);
}

Result<ExecutionSequence> CognitiveService::BuildExecutionSequence(
    const ExecutionPlan& plan,
    const IntentPlan& intent_plan,
    const IntentCapabilityAssessment& capability_assessment)
{
    return orchestration_engine_.BuildSequence(plan, intent_plan, capability_assessment);
}

Result<ExecutionSequence> CognitiveService::ExecuteApprovedSequence(
    const ExecutionSequence& sequence,
    const sovereign::governance::DecisionId& decision_id,
    const StepExecutor& executor,
    const StepVerifier* verifier,
    ExecutionReplayLedger& replay_ledger)
{
    return orchestration_engine_.ExecuteApprovedPlan(
        sequence, decision_id, executor, verifier, replay_ledger);
}

Result<ExecutionSequence> CognitiveService::ExecuteApprovedSequence(
    const ExecutionSequence& sequence,
    const sovereign::governance::DecisionId& decision_id,
    const StepExecutor& executor,
    const StepVerifier* verifier,
    const CapabilityAuthorizationProvider* authorization_provider,
    ExecutionReplayLedger& replay_ledger)
{
    return orchestration_engine_.ExecuteApprovedPlan(
        sequence, decision_id, executor, verifier, authorization_provider, replay_ledger);
}

} // namespace sovereign::cognitive
