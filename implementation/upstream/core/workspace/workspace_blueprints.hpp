#pragma once
#include "../node/node_types.hpp"
#include <cstddef>
#include <string>
#include <vector>

namespace sovereign::workspace {

struct WorkspaceBlueprint {
    std::string slug, title, role, mission, authority_boundary, maturity;
    std::vector<std::string> capabilities, os_tools, applications, functions, integrations;
};

const std::vector<WorkspaceBlueprint>& StagedBlueprints();
std::size_t StagedBlueprintCount();
const WorkspaceBlueprint* FindBlueprint(const std::string& slug);
bool IsValidWorkspaceContract(const node::LocalNodeContract& contract);

} // namespace sovereign::workspace
