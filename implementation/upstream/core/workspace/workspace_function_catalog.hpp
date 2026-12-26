#pragma once

#include <string>
#include <vector>

namespace sovereign::workspace
{

enum class WorkspaceFunctionStatus
{
    Implemented,
    PlanOnly,
    OwnerGated,
    RuntimeUnavailable,
    ServiceOnly,
    Alias,
    Unqualified
};

struct WorkspaceFunctionContract
{
    std::string id;
    std::string entrypoint;
    WorkspaceFunctionStatus status{WorkspaceFunctionStatus::Unqualified};
    std::string capability_requirement;
    std::string description;
    bool owner_session_required{false};
    bool owner_decision_required{false};
    bool runtime_provider_required{false};
    bool model_required{false};
    bool external_effects_possible{false};
    bool owner_secret_required{false};
};

const std::vector<WorkspaceFunctionContract>& WorkspaceFunctionContracts();
const WorkspaceFunctionContract* FindWorkspaceFunctionContract(const std::string& id);
const char* WorkspaceFunctionStatusName(WorkspaceFunctionStatus status) noexcept;

} // namespace sovereign::workspace
