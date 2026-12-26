#pragma once

#include <string>
#include <vector>

namespace sovereign::domain
{

enum class DataClassification
{
    Internal,
    Confidential,
    Restricted,
    HighlySensitive
};

enum class CrossWorkspaceAccessPolicy
{
    DenyByDefault,
    OwnerApprovedAudited
};

struct DomainProfile
{
    std::string name;           // canonical workspace slug
    std::string system_prompt;  // model instructions; never an authority grant
    std::vector<std::string> allowed_tools;
    std::vector<std::string> denied_actions;

    // Declarative workspace dataset. Enforcement remains in Core services,
    // capability gates, and runtime adapters—not in model instructions.
    std::string display_name;
    std::string purpose;
    DataClassification data_classification{DataClassification::Internal};
    CrossWorkspaceAccessPolicy cross_workspace_access{
        CrossWorkspaceAccessPolicy::DenyByDefault};
    bool owner_approval_required_for_consequential_actions{true};
    std::string retention_policy{"inherit_owner_policy"};
};

// Complete canonical catalog for the sixteen Sovereign workspaces.
std::vector<DomainProfile> BuiltinProfiles();

const DomainProfile* FindProfile(const std::string& name);

// Tool allowed for domain?
bool ToolAllowed(const DomainProfile& profile, const std::string& tool_name);

// True only for tools with a real implementation in DomainToolRunner.
bool IsImplementedDomainTool(const std::string& tool_name);

// Action denied for domain (beyond global policy)?
bool ActionDenied(const DomainProfile& profile, const std::string& action);

} // namespace sovereign::domain
