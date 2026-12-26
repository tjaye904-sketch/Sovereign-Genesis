#include "model_role_catalog.hpp"

namespace sovereign::model_router
{

const std::vector<ModelRoleProfile>& ModelRoleProfiles()
{
    static const std::vector<ModelRoleProfile> profiles = {
        {"general", {"text", "structured"}, 2048, 2048, 0, 8192, true, false, {}, {}, "unbound"},
        {"code", {"text", "code"}, 4096, 3072, 3072, 16384, true, false, {}, {}, "unbound"},
        {"retrieval", {"text", "embeddings", "reranking"}, 1024, 1024, 1024, 4096, true, false, {}, {}, "unbound"},
        {"analysis", {"text", "structured"}, 3072, 3072, 2048, 8192, true, false, {}, {}, "unbound"},
        {"health_summary", {"text", "structured"}, 2048, 2048, 0, 8192, true, false, {}, {}, "unbound"},
        {"reasoning", {"text"}, 4096, 3072, 3072, 16384, true, false, {}, {}, "unbound"},
        {"defensive_analysis", {"text", "code"}, 4096, 3072, 3072, 16384, true, false, {}, {}, "unbound"},
        {"operations", {"text", "code", "structured"}, 3072, 2048, 2048, 8192, true, false, {}, {}, "unbound"},
        {"workflow_planning", {"text", "structured"}, 2048, 2048, 1024, 8192, true, false, {}, {}, "unbound"},
        {"robotics_simulation", {"text", "code", "vision"}, 4096, 3072, 3072, 8192, true, false, {}, {}, "unbound"},
        {"message_drafting", {"text", "speech"}, 2048, 2048, 1024, 8192, true, false, {}, {}, "unbound"},
        {"multimodal_creation", {"text", "vision", "audio"}, 6144, 4096, 3072, 8192, true, false, {}, {}, "unbound"},
        {"model_orchestration", {"text", "code", "embeddings", "vision", "speech"}, 8192, 4096, 3072, 16384, true, false, {}, {}, "unbound"},
        {"policy_analysis", {"text", "structured"}, 2048, 2048, 1024, 8192, true, false, {}, {}, "unbound"},
        {"topology_analysis", {"text", "structured"}, 2048, 2048, 1024, 8192, true, false, {}, {}, "unbound"},
    };
    return profiles;
}

const ModelRoleProfile* FindModelRoleProfile(const std::string& id)
{
    for (const auto& profile : ModelRoleProfiles())
    {
        if (profile.id == id)
            return &profile;
    }
    return nullptr;
}

} // namespace sovereign::model_router
