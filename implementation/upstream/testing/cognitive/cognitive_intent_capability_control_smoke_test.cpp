#include "intent_types.hpp"
#include "test_require.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace sovereign::cognitive;

namespace
{
class TestDiscovery final : public CapabilityDiscoveryProvider
{
public:
    mutable int calls{0};
    bool available{true};
    bool duplicate{false};
    bool wrong_resource_scope{false};
    bool untrusted_alternate{false};
    bool fail{false};

    std::vector<CapabilityCandidate> Discover(
        const OperationRequirement& requirement) const override
    {
        ++calls;
        if (fail)
            throw std::runtime_error("discovery provider failed");
        CapabilityCandidate candidate;
        candidate.candidate_id = "candidate-1";
        candidate.provider_id = "provider.test";
        candidate.capability_id = requirement.capability_id;
        candidate.operation_id = requirement.operation_id;
        candidate.workspace_scope = requirement.workspace_scope;
        candidate.resource_scopes = requirement.resource_scopes;
        if (wrong_resource_scope && !candidate.resource_scopes.empty())
            candidate.resource_scopes[0].resource_id = "other-resource";
        candidate.availability = available
            ? CapabilityAvailability::Available
            : CapabilityAvailability::Unavailable;
        candidate.provenance = "test-provider";
        candidate.evidence_refs = {"test://discovery/1"};
        if (duplicate || untrusted_alternate)
        {
            auto second = candidate;
            second.candidate_id = "candidate-2";
            if (untrusted_alternate)
                second.availability = CapabilityAvailability::Untrusted;
            return {candidate, second};
        }
        return {candidate};
    }
};

class TestAuthorization final : public CapabilityAuthorizationProvider
{
public:
    mutable int calls{0};
    CapabilityAuthorizationStatus status{CapabilityAuthorizationStatus::Permitted};
    bool fail{false};
    mutable std::string received_digest;

    CapabilityAuthorizationResult Authorize(
        const sovereign::PrincipalId&,
        const std::string& plan_digest,
        const OperationRequirement&,
        const CapabilityCandidate&) const override
    {
        ++calls;
        if (fail)
            throw std::runtime_error("authorization provider failed");
        received_digest = plan_digest;
        return {status, "test://authorization/1", "test authorization result",
            "policy-v1", "trust://test-provider/v1", std::numeric_limits<std::uint64_t>::max()};
    }
};


IntentPlan MakePlan()
{
    IntentPlan plan;
    plan.intent.id.bytes[0] = 7;
    plan.intent.requester.bytes[0] = 9;
    plan.intent.objective = "Prepare a verified release candidate";
    plan.intent.workspace_scope = "workspace.engineering";
    plan.intent.uncertainty = 0.2;
    plan.intent.created_unix_seconds = 100;
    plan.intent.constraints = {
        {IntentConstraintKind::Must, "Preserve the active release branch"},
        {IntentConstraintKind::MustNot, "Do not deploy to production"}};
    plan.intent.resource_scopes = {
        {"repository", "sovereign-os", "read-write"}};
    plan.intent.assumptions = {"A release candidate branch already exists"};
    plan.assumptions = {"Build tools are available in the engineering workspace"};
    plan.uncertainty = 0.25;

    OperationRequirement inspect;
    inspect.requirement_id = "req.inspect";
    inspect.capability_id = "repository.read";
    inspect.operation_id = "repository.inspect";
    inspect.workspace_scope = "workspace.engineering";
    inspect.resource_scopes = {{"repository", "sovereign-os", "read"}};
    inspect.risk = OperationRisk::ReadOnly;
    inspect.reversible = true;
    inspect.uncertainty = 0.05;

    OperationRequirement validate;
    validate.requirement_id = "req.validate";
    validate.capability_id = "build.execute";
    validate.operation_id = "build.release-check";
    validate.workspace_scope = "workspace.engineering";
    validate.resource_scopes = {{"repository", "sovereign-os", "read"}};
    validate.dependency_ids = {"req.inspect"};
    validate.risk = OperationRisk::Moderate;
    validate.reversible = true;
    validate.uncertainty = 0.15;

    plan.requirements = {inspect, validate};
    return plan;
}
} // namespace

int main()
{
    auto plan = MakePlan();
    REQUIRE(ValidateIntentPlan(plan).Ok());

    const auto digest = ComputeIntentPlanSha256(plan);
    REQUIRE(!digest.empty());
    REQUIRE(digest == ComputeIntentPlanSha256(plan));

    auto changed = plan;
    changed.requirements[1].risk = OperationRisk::High;
    REQUIRE(ComputeIntentPlanSha256(changed) != digest);

    changed = plan;
    changed.intent.requester.bytes[1] = 1;
    REQUIRE(ComputeIntentPlanSha256(changed) != digest);

    changed = plan;
    changed.requirements[1].uncertainty = 0.16;
    REQUIRE(ComputeIntentPlanSha256(changed) != digest);

    changed = plan;
    changed.requirements[0].reversible = false;
    REQUIRE(ComputeIntentPlanSha256(changed) != digest);

    changed = plan;
    changed.requirements[1].dependency_ids.clear();
    REQUIRE(ComputeIntentPlanSha256(changed) != digest);

    changed = plan;
    changed.requirements[0].requirement_id = changed.requirements[1].requirement_id;
    REQUIRE(ValidateIntentPlan(changed).error == IntentValidationError::DuplicateRequirementId);

    changed = plan;
    changed.requirements[0].dependency_ids = {"missing"};
    REQUIRE(ValidateIntentPlan(changed).error == IntentValidationError::MissingDependency);

    changed = plan;
    changed.requirements[0].dependency_ids = {"req.validate"};
    REQUIRE(ValidateIntentPlan(changed).error == IntentValidationError::DependencyCycle);

    changed = plan;
    changed.requirements[0].uncertainty = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(ValidateIntentPlan(changed).error == IntentValidationError::InvalidRequirement);

    changed = plan;
    changed.intent.resource_scopes[0].access_scope = "read";
    changed.requirements[0].resource_scopes[0].access_scope = "write";
    REQUIRE(ValidateIntentPlan(changed).error == IntentValidationError::InvalidResourceScope);

    changed = plan;
    changed.intent.id = {};
    REQUIRE(ValidateIntentPlan(changed).error == IntentValidationError::InvalidIntentId);

    TestDiscovery discovery;
    TestAuthorization authorization;
    auto assessment = AssessIntentCapabilities(plan, discovery, authorization);
    REQUIRE(assessment.ValidationError() == IntentValidationError::Ok);
    REQUIRE(assessment.IntentPlanSha256() == digest);
    REQUIRE(discovery.calls == 2);
    REQUIRE(authorization.calls == 2);
    REQUIRE(authorization.received_digest == digest);
    REQUIRE(assessment.Authorized());
    REQUIRE(assessment.Matches(plan));

    auto changed_plan = plan;
    changed_plan.intent.objective += " with altered scope";
    REQUIRE(!assessment.Matches(changed_plan));

    discovery.duplicate = true;
    assessment = AssessIntentCapabilities(plan, discovery, authorization);
    REQUIRE(!assessment.Authorized());
    REQUIRE(authorization.calls == 2);

    discovery.duplicate = false;
    discovery.untrusted_alternate = true;
    assessment = AssessIntentCapabilities(plan, discovery, authorization);
    REQUIRE(!assessment.Authorized());
    REQUIRE(authorization.calls == 2);

    discovery.untrusted_alternate = false;
    discovery.wrong_resource_scope = true;
    assessment = AssessIntentCapabilities(plan, discovery, authorization);
    REQUIRE(!assessment.Authorized());
    REQUIRE(authorization.calls == 2);

    discovery.wrong_resource_scope = false;
    discovery.available = false;
    assessment = AssessIntentCapabilities(plan, discovery, authorization);
    REQUIRE(!assessment.Authorized());
    REQUIRE(authorization.calls == 2);

    discovery.available = true;
    authorization.status = CapabilityAuthorizationStatus::Locked;
    assessment = AssessIntentCapabilities(plan, discovery, authorization);
    REQUIRE(!assessment.Authorized());

    authorization.status = CapabilityAuthorizationStatus::Permitted;
    authorization.fail = true;
    assessment = AssessIntentCapabilities(plan, discovery, authorization);
    REQUIRE(!assessment.Authorized());
    REQUIRE(authorization.calls == 6);
    authorization.fail = false;

    discovery.fail = true;
    assessment = AssessIntentCapabilities(plan, discovery, authorization);
    REQUIRE(!assessment.Authorized());
    REQUIRE(authorization.calls == 6);
    discovery.fail = false;

    changed = plan;
    changed.intent.objective.clear();
    assessment = AssessIntentCapabilities(changed, discovery, authorization);
    REQUIRE(assessment.ValidationError() == IntentValidationError::MissingObjective);
    REQUIRE(discovery.calls == 16);
    REQUIRE(authorization.calls == 6);

    std::cout << "cognitive_intent_capability_control_smoke_test: OK\n";
    return 0;
}
