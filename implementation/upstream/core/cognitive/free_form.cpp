#include "free_form.hpp"

#include "memory_engine.hpp"
#include "../workspace/workspace_types.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <iomanip>
#include <sstream>

namespace sovereign::cognitive
{

std::uint64_t FreeFormEngine::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

std::string FreeFormEngine::NewId()
{
    std::ostringstream id;
    id << "free-form-" << std::hex << next_id_++;
    return id.str();
}

FreeFormSession FreeFormEngine::Activate(
    const std::string& owner,
    const std::string& workspace)
{
    FreeFormSession session;
    if (owner.empty() || workspace.empty())
    {
        return session;
    }

    session.id = NewId();
    session.owner = owner;
    session.workspace = workspace;
    session.state = FreeFormState::Active;
    session.unix_seconds = Now();
    sessions_.emplace(session.id, session);
    return session;
}

std::optional<FreeFormSession> FreeFormEngine::Harvest(const std::string& session_id)
{
    auto it = sessions_.find(session_id);
    if (it == sessions_.end() || it->second.state != FreeFormState::Active)
    {
        return std::nullopt;
    }

    it->second.state = FreeFormState::HarvestPending;
    it->second.unix_seconds = Now();
    return it->second;
}

memory::Result<void> FreeFormEngine::Harvest(
    memory::MemoryEngine& memory,
    const std::string& session_id,
    const std::string& body)
{
    memory::Result<void> result;
    const auto it = sessions_.find(session_id);
    if (it == sessions_.end())
    {
        result.error = memory::MemoryError::NotFound;
        return result;
    }
    if (it->second.state != FreeFormState::HarvestPending ||
        body.empty() ||
        std::all_of(body.begin(), body.end(), [](unsigned char ch) {
            return std::isspace(ch) != 0;
        }))
    {
        result.error = memory::MemoryError::InvalidArgument;
        return result;
    }

    memory::MemoryRecord record;
    record.body = body;
    record.metadata.owner = it->second.owner;
    record.metadata.workspace = it->second.workspace;
    record.metadata.provenance = "free-form-explicit-harvest";
    record.metadata.retention_class = memory::RetentionClass::FreeFormHarvest;
    record.metadata.consent_state = memory::MemoryConsentState::Granted;
    const auto appended = memory.Append(record);
    if (!appended.Ok())
    {
        result.error = appended.error;
        return result;
    }

    it->second.state = FreeFormState::Closed;
    it->second.unix_seconds = Now();
    return result;
}

bool FreeFormEngine::Exit(const std::string& session_id)
{
    auto it = sessions_.find(session_id);
    if (it == sessions_.end())
    {
        return false;
    }

    it->second.state = FreeFormState::Closed;
    it->second.unix_seconds = Now();
    return true;
}

bool FreeFormEngine::IsActive(const std::string& session_or_workspace) const
{
    std::string workspace_name = session_or_workspace;
    const auto session = sessions_.find(session_or_workspace);
    if (session != sessions_.end())
    {
        workspace_name = session->second.workspace;
    }

    return std::any_of(
        sessions_.begin(), sessions_.end(), [&](const auto& entry) {
            return entry.second.workspace == workspace_name &&
                   (entry.second.state == FreeFormState::Active ||
                    entry.second.state == FreeFormState::HarvestPending);
        });
}

workspace::WorkspaceInteractionMode FreeFormEngine::WorkspaceMode(
    const std::string& session_or_workspace) const
{
    return IsActive(session_or_workspace)
        ? workspace::WorkspaceInteractionMode::FreeForm
        : workspace::WorkspaceInteractionMode::Normal;
}

std::optional<FreeFormSession> FreeFormEngine::Status(const std::string& session_id) const
{
    const auto it = sessions_.find(session_id);
    if (it == sessions_.end())
    {
        return std::nullopt;
    }
    return it->second;
}

} // namespace sovereign::cognitive
