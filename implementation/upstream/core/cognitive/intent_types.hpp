#pragma once

#include "cognitive_types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace sovereign::cognitive
{

enum class IntentConstraintKind : std::uint8_t
{
    Must = 0,
    MustNot = 1,
    Prefer = 2,
    Avoid = 3
};

struct IntentConstraint
{
    IntentConstraintKind kind{IntentConstraintKind::Must};
    std::string statement;
};

struct IntentResourceScope
{
    std::string resource_type;
    std::string resource_id;
    std::string access_scope;
    bool operator==(const IntentResourceScope&) const = default;
};

struct UserIntent
{
    AnalysisId id{};
    PrincipalId requester{};
    std::string objective;
    std::vector<IntentConstraint> constraints;
    std::string workspace_scope;
    std::vector<IntentResourceScope> resource_scopes;
    std::vector<std::string> assumptions;
    double uncertainty{1.0};
    std::uint64_t created_unix_seconds{0};
};

enum class OperationRisk : std::uint8_t
{
    ReadOnly = 0,
    Low = 1,
    Moderate = 2,
    High = 3,
    Critical = 4
};

struct OperationRequirement
{
    std::string requirement_id;
    std::string capability_id;
    std::string operation_id;
    std::string workspace_scope;
    std::vector<IntentResourceScope> resource_scopes;
    std::vector<std::string> dependency_ids;
    OperationRisk risk{OperationRisk::High};
    bool reversible{false};
    double uncertainty{1.0};
};

struct IntentPlan
{
    UserIntent intent;
    std::vector<OperationRequirement> requirements;
    std::vector<std::string> assumptions;
    double uncertainty{1.0};
};

enum class IntentValidationError : std::uint8_t
{
    Ok = 0,
    MissingRequester,
    InvalidIntentId,
    MissingObjective,
    MissingWorkspaceScope,
    InvalidUncertainty,
    InvalidConstraint,
    InvalidResourceScope,
    MissingRequirements,
    DuplicateRequirementId,
    InvalidRequirement,
    MissingDependency,
    DependencyCycle,
    AssumptionEmpty,
    DigestFailure
};

struct IntentValidationResult
{
    IntentValidationError error{IntentValidationError::Ok};
    std::string detail;
    [[nodiscard]] bool Ok() const noexcept
    {
        return error == IntentValidationError::Ok;
    }
};

[[nodiscard]] IntentValidationResult ValidateIntentPlan(const IntentPlan& plan);
[[nodiscard]] std::string ComputeIntentPlanSha256(const IntentPlan& plan);

enum class CapabilityAvailability : std::uint8_t
{
    Available = 0,
    Unavailable = 1,
    Incompatible = 2,
    Untrusted = 3,
    Ambiguous = 4,
    Unknown = 5
};

struct CapabilityCandidate
{
    std::string candidate_id;
    std::string provider_id;
    std::string capability_id;
    std::string operation_id;
    std::string workspace_scope;
    std::vector<IntentResourceScope> resource_scopes;
    CapabilityAvailability availability{CapabilityAvailability::Unknown};
    std::string provenance;
    std::vector<std::string> evidence_refs;
    std::string constraints;
};

class CapabilityDiscoveryProvider
{
public:
    virtual ~CapabilityDiscoveryProvider() = default;

    // Descriptive only: implementations must not mutate capability state,
    // grant permissions, approve governance, unlock capabilities, or execute.
    virtual std::vector<CapabilityCandidate> Discover(
        const OperationRequirement& requirement) const = 0;
};

enum class CapabilityAuthorizationStatus : std::uint8_t
{
    Permitted = 0,
    Denied = 1,
    Unavailable = 2,
    Locked = 3,
    Disabled = 4,
    ScopeMismatch = 5,
    Unknown = 6,
    Revoked = 7,
    Expired = 8,
    Stale = 9,
    ProviderUntrusted = 10,
    PolicyChanged = 11
};

struct CapabilityAuthorizationResult
{
    CapabilityAuthorizationStatus status{CapabilityAuthorizationStatus::Unknown};
    std::string decision_ref;
    std::string detail;
    std::string policy_version;
    std::string provider_trust_ref;
    std::uint64_t expires_unix_seconds{0};
};

class CapabilityAuthorizationProvider
{
public:
    virtual ~CapabilityAuthorizationProvider() = default;

    // Evaluates permission for one exact requester/plan/requirement. It does
    // not execute, unlock, grant consent, or substitute for Owner governance.
    virtual CapabilityAuthorizationResult Authorize(
        const PrincipalId& requester,
        const std::string& intent_plan_sha256,
        const OperationRequirement& requirement,
        const CapabilityCandidate& candidate) const = 0;

    // Rechecks the exact plan, requester, operation, candidate, provider trust,
    // policy version, and original decision immediately before each dispatch.
    // The default fails closed so legacy providers cannot silently skip this gate.
    virtual CapabilityAuthorizationResult Revalidate(
        const PrincipalId&, const std::string&, const OperationRequirement&,
        const CapabilityCandidate&, const std::string&, const std::string&,
        const std::string&, std::uint64_t) const
    {
        return {CapabilityAuthorizationStatus::Unavailable, {},
            "authorization revalidation is not implemented", {}, {}, 0};
    }
};

struct CapabilityRequirementAssessment
{
    std::string requirement_id;
    std::string capability_id;
    std::string operation_id;
    std::string workspace_scope;
    std::vector<IntentResourceScope> resource_scopes;
    std::vector<CapabilityCandidate> candidates;
    CapabilityAuthorizationResult authorization;
};

struct CapabilityBinding
{
    std::string requirement_id;
    std::string candidate_id;
    std::string provider_id;
    std::string capability_id;
    std::string operation_id;
    std::string workspace_scope;
    CapabilityAvailability candidate_availability{CapabilityAvailability::Unknown};
    std::vector<IntentResourceScope> resource_scopes;
    std::string provenance;
    std::vector<std::string> evidence_refs;
    std::string constraints;
    std::string authorization_decision_ref;
    std::string authorization_policy_version;
    std::string provider_trust_ref;
    std::uint64_t authorization_expires_unix_seconds{0};
};

class IntentCapabilityAssessment
{
public:
    [[nodiscard]] bool Authorized() const noexcept;
    [[nodiscard]] IntentValidationError ValidationError() const noexcept;
    [[nodiscard]] bool Matches(const IntentPlan& plan) const;
    [[nodiscard]] const std::string& IntentPlanSha256() const noexcept;
    [[nodiscard]] const std::vector<CapabilityRequirementAssessment>& Assessments() const noexcept;
    [[nodiscard]] std::vector<CapabilityBinding> Bindings() const;

private:
    friend IntentCapabilityAssessment AssessIntentCapabilities(
        const IntentPlan&,
        const CapabilityDiscoveryProvider&,
        const CapabilityAuthorizationProvider&);

    IntentValidationError validation_error_{IntentValidationError::Ok};
    std::string intent_plan_sha256_;
    std::vector<CapabilityRequirementAssessment> requirements_;
};

// Discovery and authorization are called through separate injected contracts.
// No discovery result is interpreted as permission; every requirement must
// independently receive an explicit Permitted result or the assessment fails.
[[nodiscard]] IntentCapabilityAssessment AssessIntentCapabilities(
    const IntentPlan& plan,
    const CapabilityDiscoveryProvider& discovery,
    const CapabilityAuthorizationProvider& authorization);

} // namespace sovereign::cognitive
