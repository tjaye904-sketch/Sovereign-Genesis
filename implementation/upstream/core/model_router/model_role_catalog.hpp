#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sovereign::model_router
{

struct ModelRoleProfile
{
    std::string id;
    std::vector<std::string> required_modalities;
    std::uint32_t minimum_system_ram_mb{1024};
    std::uint32_t model_memory_budget_mb{1024};
    std::uint32_t gpu_memory_budget_mb{0};
    std::uint32_t context_window_tokens{4096};
    bool cpu_fallback_allowed{true};
    bool remote_allowed{false};
    std::string artifact_id;
    std::string artifact_digest;
    std::string artifact_state{"unbound"};
};

const std::vector<ModelRoleProfile>& ModelRoleProfiles();
const ModelRoleProfile* FindModelRoleProfile(const std::string& id);

} // namespace sovereign::model_router
