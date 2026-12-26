#pragma once

#include "memory_types.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

namespace sovereign::memory
{
class MemoryEngine;
}

namespace sovereign::workspace
{
enum class WorkspaceInteractionMode : std::uint8_t;
}

namespace sovereign::cognitive
{

enum class FreeFormState : std::uint8_t
{
    Inactive,
    Active,
    HarvestPending,
    Closed
};

struct FreeFormSession
{
    std::string id;
    std::string owner;
    std::string workspace;
    FreeFormState state{FreeFormState::Inactive};
    std::uint64_t unix_seconds{0};
};

class FreeFormEngine
{
public:
    FreeFormSession Activate(const std::string& owner, const std::string& workspace = {});
    std::optional<FreeFormSession> Harvest(const std::string& session_id);
    memory::Result<void> Harvest(
        memory::MemoryEngine& memory,
        const std::string& session_id,
        const std::string& body);
    bool Exit(const std::string& session_id);
    bool IsActive(const std::string& session_or_workspace) const;
    workspace::WorkspaceInteractionMode WorkspaceMode(
        const std::string& session_or_workspace) const;
    std::optional<FreeFormSession> Status(const std::string& session_id) const;

private:
    static std::uint64_t Now();
    std::string NewId();

    std::uint64_t next_id_{1};
    std::unordered_map<std::string, FreeFormSession> sessions_;
};

} // namespace sovereign::cognitive
