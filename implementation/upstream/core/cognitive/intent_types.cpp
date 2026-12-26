#include "intent_types.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <openssl/evp.h>
#include <set>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace sovereign::cognitive
{
namespace
{
void Append(std::string& out, std::string_view value)
{
    out += std::to_string(value.size());
    out.push_back(':');
    out.append(value);
    out.push_back('|');
}

void AppendDouble(std::string& out, double value)
{
    std::ostringstream encoded;
    encoded << std::hexfloat << value;
    Append(out, encoded.str());
}

bool NonZero(const PrincipalId& id)
{
    return std::any_of(id.bytes.begin(), id.bytes.end(),
        [](std::uint8_t value) { return value != 0; });
}

bool NonZero(const AnalysisId& id)
{
    return std::any_of(id.bytes.begin(), id.bytes.end(),
        [](std::uint8_t value) { return value != 0; });
}

bool ValidResource(const IntentResourceScope& scope)
{
    return !scope.resource_type.empty() &&
        !scope.resource_id.empty() &&
        !scope.access_scope.empty();
}

bool AccessScopeCovers(
    const std::string& declared_scope,
    const std::string& requested_scope)
{
    if (declared_scope == requested_scope)
        return true;
    if (declared_scope == "read-write" &&
        (requested_scope == "read" || requested_scope == "write"))
        return true;
    return false;
}

bool ValidUncertainty(double value)
{
    return std::isfinite(value) && value >= 0.0 && value <= 1.0;
}

void AppendResource(std::string& out, const IntentResourceScope& scope)
{
    Append(out, scope.resource_type);
    Append(out, scope.resource_id);
    Append(out, scope.access_scope);
}

std::string CanonicalIntentPlan(const IntentPlan& plan)
{
    std::string out = "sovereign.intent-plan.v1|";
    Append(out, std::string_view(
        reinterpret_cast<const char*>(plan.intent.id.bytes.data()),
        plan.intent.id.bytes.size()));
    Append(out, std::string_view(
        reinterpret_cast<const char*>(plan.intent.requester.bytes.data()),
        plan.intent.requester.bytes.size()));
    Append(out, plan.intent.objective);
    Append(out, plan.intent.workspace_scope);
    AppendDouble(out, plan.intent.uncertainty);
    Append(out, std::to_string(plan.intent.created_unix_seconds));

    Append(out, std::to_string(plan.intent.constraints.size()));
    for (const auto& constraint : plan.intent.constraints)
    {
        Append(out, std::to_string(static_cast<unsigned>(constraint.kind)));
        Append(out, constraint.statement);
    }

    Append(out, std::to_string(plan.intent.resource_scopes.size()));
    for (const auto& scope : plan.intent.resource_scopes)
        AppendResource(out, scope);

    Append(out, std::to_string(plan.intent.assumptions.size()));
    for (const auto& assumption : plan.intent.assumptions)
        Append(out, assumption);

    Append(out, std::to_string(plan.assumptions.size()));
    for (const auto& assumption : plan.assumptions)
        Append(out, assumption);
    AppendDouble(out, plan.uncertainty);

    Append(out, std::to_string(plan.requirements.size()));
    for (const auto& requirement : plan.requirements)
    {
        Append(out, requirement.requirement_id);
        Append(out, requirement.capability_id);
        Append(out, requirement.operation_id);
        Append(out, requirement.workspace_scope);
        Append(out, std::to_string(static_cast<unsigned>(requirement.risk)));
        Append(out, requirement.reversible ? "1" : "0");
        AppendDouble(out, requirement.uncertainty);

        Append(out, std::to_string(requirement.resource_scopes.size()));
        for (const auto& scope : requirement.resource_scopes)
            AppendResource(out, scope);

        Append(out, std::to_string(requirement.dependency_ids.size()));
        for (const auto& dependency : requirement.dependency_ids)
            Append(out, dependency);
    }
    return out;
}

bool CandidateDescribesRequirement(
    const OperationRequirement& requirement,
    const CapabilityCandidate& candidate)
{
    if (candidate.capability_id != requirement.capability_id ||
        candidate.operation_id != requirement.operation_id ||
        candidate.workspace_scope != requirement.workspace_scope)
        return false;

    return std::all_of(
        requirement.resource_scopes.begin(), requirement.resource_scopes.end(),
        [&](const IntentResourceScope& required) {
            return std::any_of(
                candidate.resource_scopes.begin(), candidate.resource_scopes.end(),
                [&](const IntentResourceScope& provided) {
                    return provided.resource_type == required.resource_type &&
                        provided.resource_id == required.resource_id &&
                        provided.access_scope == required.access_scope;
                });
        });
}

bool CandidateCompatible(const OperationRequirement& requirement, const CapabilityCandidate& candidate)
{
    if (candidate.candidate_id.empty() || candidate.provider_id.empty() || candidate.provenance.empty() || candidate.capability_id != requirement.capability_id || candidate.operation_id != requirement.operation_id || candidate.workspace_scope != requirement.workspace_scope) return false;
    return std::all_of(requirement.resource_scopes.begin(), requirement.resource_scopes.end(), [&](const IntentResourceScope& required) {
        return std::any_of(candidate.resource_scopes.begin(), candidate.resource_scopes.end(), [&](const IntentResourceScope& provided) {
            return provided.resource_type == required.resource_type && provided.resource_id == required.resource_id && provided.access_scope == required.access_scope;
        });
    });
}

bool CandidateMatches(const OperationRequirement& requirement, const CapabilityCandidate& candidate)
{
    return candidate.availability == CapabilityAvailability::Available && CandidateCompatible(requirement, candidate);
}

} // namespace

IntentValidationResult ValidateIntentPlan(const IntentPlan& plan)
{
    const auto fail = [](IntentValidationError error, std::string detail) {
        return IntentValidationResult{error, std::move(detail)};
    };

    if (!NonZero(plan.intent.id))
        return fail(IntentValidationError::InvalidIntentId, "intent ID is zero");
    if (!NonZero(plan.intent.requester))
        return fail(IntentValidationError::MissingRequester, "requester identity is zero");
    if (plan.intent.objective.empty())
        return fail(IntentValidationError::MissingObjective, "objective is empty");
    if (plan.intent.workspace_scope.empty())
        return fail(IntentValidationError::MissingWorkspaceScope, "workspace scope is empty");
    if (!ValidUncertainty(plan.intent.uncertainty) || !ValidUncertainty(plan.uncertainty))
        return fail(IntentValidationError::InvalidUncertainty, "uncertainty must be finite and within [0,1]");

    for (const auto& constraint : plan.intent.constraints)
    {
        if (constraint.statement.empty() ||
            static_cast<unsigned>(constraint.kind) > static_cast<unsigned>(IntentConstraintKind::Avoid))
            return fail(IntentValidationError::InvalidConstraint, "constraint kind or statement is invalid");
    }
    for (const auto& scope : plan.intent.resource_scopes)
    {
        if (!ValidResource(scope))
            return fail(IntentValidationError::InvalidResourceScope, "intent resource scope is incomplete");
    }
    for (const auto& assumption : plan.intent.assumptions)
    {
        if (assumption.empty())
            return fail(IntentValidationError::AssumptionEmpty, "intent assumption is empty");
    }
    for (const auto& assumption : plan.assumptions)
    {
        if (assumption.empty())
            return fail(IntentValidationError::AssumptionEmpty, "plan assumption is empty");
    }
    if (plan.requirements.empty())
        return fail(IntentValidationError::MissingRequirements, "intent plan has no operation requirements");

    std::unordered_map<std::string, const OperationRequirement*> by_id;
    for (const auto& requirement : plan.requirements)
    {
        if (requirement.requirement_id.empty() ||
            requirement.capability_id.empty() ||
            requirement.operation_id.empty() ||
            requirement.workspace_scope.empty() ||
            static_cast<unsigned>(requirement.risk) > static_cast<unsigned>(OperationRisk::Critical) ||
            !ValidUncertainty(requirement.uncertainty))
            return fail(IntentValidationError::InvalidRequirement, "operation requirement fields are invalid");

        if (requirement.workspace_scope != plan.intent.workspace_scope)
            return fail(IntentValidationError::InvalidRequirement, "requirement workspace scope differs from user intent");

        if (!by_id.emplace(requirement.requirement_id, &requirement).second)
            return fail(IntentValidationError::DuplicateRequirementId, "duplicate requirement ID");

        std::set<std::string> dependency_ids;
        for (const auto& dependency : requirement.dependency_ids)
        {
            if (dependency.empty() || !dependency_ids.insert(dependency).second)
                return fail(IntentValidationError::InvalidRequirement, "dependency ID is empty or duplicated");
        }
        for (const auto& scope : requirement.resource_scopes)
        {
            if (!ValidResource(scope))
                return fail(IntentValidationError::InvalidResourceScope, "requirement resource scope is incomplete");
            const bool declared_by_intent = std::any_of(
                plan.intent.resource_scopes.begin(), plan.intent.resource_scopes.end(),
                [&](const IntentResourceScope& declared) {
                    return declared.resource_type == scope.resource_type &&
                        declared.resource_id == scope.resource_id &&
                        AccessScopeCovers(declared.access_scope, scope.access_scope);
                });
            if (!declared_by_intent)
                return fail(IntentValidationError::InvalidResourceScope,
                    "requirement references a resource outside the user's declared intent scope");
        }
    }

    for (const auto& requirement : plan.requirements)
    {
        for (const auto& dependency : requirement.dependency_ids)
        {
            if (by_id.find(dependency) == by_id.end())
                return fail(IntentValidationError::MissingDependency, "dependency ID does not exist");
            if (dependency == requirement.requirement_id)
                return fail(IntentValidationError::DependencyCycle, "requirement depends on itself");
        }
    }

    enum class Visit : std::uint8_t { Unseen, Active, Complete };
    std::unordered_map<std::string, Visit> visits;
    for (const auto& entry : by_id)
        visits.emplace(entry.first, Visit::Unseen);

    const auto visit = [&](const auto& self, const std::string& id) -> bool {
        auto& state = visits.at(id);
        if (state == Visit::Active)
            return false;
        if (state == Visit::Complete)
            return true;
        state = Visit::Active;
        for (const auto& dependency : by_id.at(id)->dependency_ids)
        {
            if (!self(self, dependency))
                return false;
        }
        state = Visit::Complete;
        return true;
    };

    for (const auto& entry : by_id)
    {
        if (!visit(visit, entry.first))
            return fail(IntentValidationError::DependencyCycle, "operation dependency graph contains a cycle");
    }

    return {};
}

std::string ComputeIntentPlanSha256(const IntentPlan& plan)
{
    if (!ValidateIntentPlan(plan).Ok())
        return {};

    const auto canonical = CanonicalIntentPlan(plan);
    std::array<unsigned char, 32> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(canonical.data(), canonical.size(), digest.data(),
            &digest_size, EVP_sha256(), nullptr) != 1 || digest_size != digest.size())
        return {};

    std::ostringstream encoded;
    encoded << "sha256:" << std::hex << std::setfill('0');
    for (const auto byte : digest)
        encoded << std::setw(2) << static_cast<unsigned int>(byte);
    return encoded.str();
}

bool IntentCapabilityAssessment::Authorized() const noexcept
{
    if (validation_error_ != IntentValidationError::Ok ||
        intent_plan_sha256_.empty() || requirements_.empty())
        return false;

    return std::all_of(requirements_.begin(), requirements_.end(),
        [](const CapabilityRequirementAssessment& assessment) {
            const OperationRequirement requirement{
                assessment.requirement_id,
                assessment.capability_id,
                assessment.operation_id,
                assessment.workspace_scope,
                assessment.resource_scopes,
                {}, OperationRisk::High, false, 1.0};

            const auto matches = std::count_if(
                assessment.candidates.begin(), assessment.candidates.end(),
                [&](const CapabilityCandidate& candidate) {
                    return CandidateMatches(requirement, candidate);
                });
            const bool unresolved_alternative = std::any_of(
                assessment.candidates.begin(), assessment.candidates.end(),
                [&](const CapabilityCandidate& candidate) {
                    return (candidate.availability == CapabilityAvailability::Untrusted ||
                        candidate.availability == CapabilityAvailability::Ambiguous ||
                        candidate.availability == CapabilityAvailability::Unknown) &&
                        CandidateDescribesRequirement(requirement, candidate);
                });

            return matches == 1 && !unresolved_alternative &&
                assessment.authorization.status == CapabilityAuthorizationStatus::Permitted &&
                !assessment.authorization.decision_ref.empty() &&
                !assessment.authorization.policy_version.empty() &&
                !assessment.authorization.provider_trust_ref.empty() &&
                assessment.authorization.expires_unix_seconds != 0;
        });
}

IntentValidationError IntentCapabilityAssessment::ValidationError() const noexcept
{
    return validation_error_;
}

bool IntentCapabilityAssessment::Matches(const IntentPlan& plan) const
{
    return validation_error_ == IntentValidationError::Ok &&
        !intent_plan_sha256_.empty() &&
        intent_plan_sha256_ == ComputeIntentPlanSha256(plan);
}

const std::string& IntentCapabilityAssessment::IntentPlanSha256() const noexcept
{
    return intent_plan_sha256_;
}

const std::vector<CapabilityRequirementAssessment>&
IntentCapabilityAssessment::Assessments() const noexcept
{
    return requirements_;
}

std::vector<CapabilityBinding> IntentCapabilityAssessment::Bindings() const
{
    std::vector<CapabilityBinding> bindings;
    if (!Authorized())
        return bindings;

    bindings.reserve(requirements_.size());
    for (const auto& assessment : requirements_)
    {
        const OperationRequirement requirement{
            assessment.requirement_id,
            assessment.capability_id,
            assessment.operation_id,
            assessment.workspace_scope,
            assessment.resource_scopes,
            {}, OperationRisk::High, false, 1.0};
        const auto candidate = std::find_if(
            assessment.candidates.begin(), assessment.candidates.end(),
            [&](const CapabilityCandidate& item) {
                return CandidateMatches(requirement, item);
            });
        if (candidate == assessment.candidates.end())
            return {};

        CapabilityBinding binding;
        binding.requirement_id = assessment.requirement_id;
        binding.candidate_id = candidate->candidate_id;
        binding.provider_id = candidate->provider_id;
        binding.capability_id = candidate->capability_id;
        binding.operation_id = candidate->operation_id;
        binding.workspace_scope = candidate->workspace_scope;
        binding.candidate_availability = candidate->availability;
        binding.resource_scopes = candidate->resource_scopes;
        binding.provenance = candidate->provenance;
        binding.evidence_refs = candidate->evidence_refs;
        binding.constraints = candidate->constraints;
        binding.authorization_decision_ref = assessment.authorization.decision_ref;
        binding.authorization_policy_version = assessment.authorization.policy_version;
        binding.provider_trust_ref = assessment.authorization.provider_trust_ref;
        binding.authorization_expires_unix_seconds = assessment.authorization.expires_unix_seconds;
        bindings.push_back(std::move(binding));
    }
    return bindings;
}

IntentCapabilityAssessment AssessIntentCapabilities(
    const IntentPlan& plan,
    const CapabilityDiscoveryProvider& discovery,
    const CapabilityAuthorizationProvider& authorization)
{
    IntentCapabilityAssessment assessment;
    const auto validation = ValidateIntentPlan(plan);
    assessment.validation_error_ = validation.error;
    if (!validation.Ok())
        return assessment;

    assessment.intent_plan_sha256_ = ComputeIntentPlanSha256(plan);
    if (assessment.intent_plan_sha256_.empty())
    {
        assessment.validation_error_ = IntentValidationError::DigestFailure;
        return assessment;
    }

    assessment.requirements_.reserve(plan.requirements.size());
    for (const auto& requirement : plan.requirements)
    {
        CapabilityRequirementAssessment item;
        item.requirement_id = requirement.requirement_id;
        item.capability_id = requirement.capability_id;
        item.operation_id = requirement.operation_id;
        item.workspace_scope = requirement.workspace_scope;
        item.resource_scopes = requirement.resource_scopes;
        try
        {
            item.candidates = discovery.Discover(requirement);
        }
        catch (...)
        {
            item.candidates.clear();
        }

        const auto candidate = std::find_if(
            item.candidates.begin(), item.candidates.end(),
            [&](const CapabilityCandidate& value) {
                return CandidateMatches(requirement, value);
            });
        const auto compatible_count = std::count_if(
            item.candidates.begin(), item.candidates.end(),
            [&](const CapabilityCandidate& value) {
                return CandidateCompatible(requirement, value);
            });
        const bool unresolved_alternative = std::any_of(
            item.candidates.begin(), item.candidates.end(),
            [&](const CapabilityCandidate& value) {
                return (value.availability == CapabilityAvailability::Untrusted ||
                    value.availability == CapabilityAvailability::Ambiguous ||
                    value.availability == CapabilityAvailability::Unknown) &&
                    CandidateDescribesRequirement(requirement, value);
            });
        if (compatible_count == 1 && !unresolved_alternative &&
            candidate != item.candidates.end())
        {
            try
            {
                item.authorization = authorization.Authorize(
                    plan.intent.requester, assessment.intent_plan_sha256_,
                    requirement, *candidate);
            }
            catch (...)
            {
                item.authorization = {
                    CapabilityAuthorizationStatus::Unavailable, {},
                    "authorization provider failed", {}, {}, 0};
            }
        }
        else
        {
            const bool ambiguous = compatible_count > 1 || unresolved_alternative;
            const bool no_candidates = item.candidates.empty();
            item.authorization = {
                ambiguous ? CapabilityAuthorizationStatus::Unknown
                          : CapabilityAuthorizationStatus::Unavailable,
                {},
                ambiguous ? "capability discovery is ambiguous or untrusted"
                          : (no_candidates
                              ? "no eligible provider discovered for exact capability, operation, and resource scope"
                              : "no unique compatible available capability candidate"),
                {}, {}, 0};
        }
        assessment.requirements_.push_back(std::move(item));
    }
    return assessment;
}

} // namespace sovereign::cognitive
