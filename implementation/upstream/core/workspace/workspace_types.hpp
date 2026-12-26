#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace sovereign::workspace
{

struct WorkspaceId
{
    std::array<std::uint8_t, 16> bytes{};
};

inline bool operator==(const WorkspaceId& a, const WorkspaceId& b) noexcept
{
    return a.bytes == b.bytes;
}

enum class WorkspaceStatus : std::uint8_t
{
    Active = 1,
    Archived = 2,
    Suspended = 3  // L1.3 controller — logical pause (no VM yet)
};

enum class WorkspaceInteractionMode : std::uint8_t
{
    Normal = 0,
    FreeForm = 1,
    Adversarial = 2,
    HealthWarn = 3
};

struct WorkspaceModeChange
{
    WorkspaceId workspace_id;
    std::string workspace_name;
    WorkspaceInteractionMode previous_mode;
    WorkspaceInteractionMode current_mode;
    std::uint64_t unix_seconds;
};

inline const char* Name(WorkspaceInteractionMode mode) noexcept
{
    switch (mode)
    {
    case WorkspaceInteractionMode::Normal: return "normal";
    case WorkspaceInteractionMode::FreeForm: return "free-form";
    case WorkspaceInteractionMode::Adversarial: return "adversarial";
    case WorkspaceInteractionMode::HealthWarn: return "health-warn";
    }
    return "normal";
}

inline WorkspaceInteractionMode Parse(const std::string& name) noexcept
{
    if (name == "free-form") return WorkspaceInteractionMode::FreeForm;
    if (name == "adversarial") return WorkspaceInteractionMode::Adversarial;
    if (name == "health-warn") return WorkspaceInteractionMode::HealthWarn;
    return WorkspaceInteractionMode::Normal;
}

struct Workspace
{
    WorkspaceId id{};
    std::string name;
    std::string kind; // e.g. development, knowledge
    WorkspaceStatus status{WorkspaceStatus::Active};
    std::uint64_t created_unix_seconds{0};
    WorkspaceInteractionMode interaction_mode{WorkspaceInteractionMode::Normal};
};

enum class WorkspaceError : std::uint8_t
{
    Ok = 0,
    NotFound,
    AlreadyExists,
    InvalidArgument,
    StorageFailure,
    EntropyUnavailable
};

template <typename T>
struct Result
{
    WorkspaceError error{WorkspaceError::Ok};
    T value{};
    [[nodiscard]] bool Ok() const noexcept
    {
        return error == WorkspaceError::Ok;
    }
};

template <>
struct Result<void>
{
    WorkspaceError error{WorkspaceError::Ok};
    [[nodiscard]] bool Ok() const noexcept
    {
        return error == WorkspaceError::Ok;
    }
};

} // namespace sovereign::workspace
