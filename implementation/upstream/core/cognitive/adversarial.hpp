#pragma once

#include "../memory/memory_types.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>

namespace sovereign::memory
{
class MemoryEngine;
}

namespace sovereign::cognitive
{

enum class AdversarialMode : std::uint8_t
{
    Pressure,
    RedTeam,
    DevilAdvocate,
    StressTest
};

enum class AdversarialState : std::uint8_t
{
    Inactive,
    Active,
    Cooldown
};

enum class AdversarialCommandResult : std::uint8_t
{
    Activated,
    Exited,
    Ignored,
    ConsentRequired,
    CooldownActive,
    AlreadyActive,
    NotActive,
    ModeRequired,
    InvalidMode
};

class AdversarialEngine
{
public:
    static constexpr std::uint64_t CooldownSeconds = 15 * 60;
    static constexpr const char* ActivationPhrase = "get there";
    static constexpr const char* ExitPhrase = "im done";
    static constexpr const char* OutLoudConfirmationPhrase = "say it out loud";

    AdversarialCommandResult ProcessPhrase(
        const std::string& phrase,
        std::optional<AdversarialMode> requested_mode = std::nullopt,
        bool explicit_consent = false,
        std::uint64_t now_unix_seconds = 0);
    AdversarialCommandResult ProcessPhrase(
        const std::string& session_id,
        const std::string& phrase,
        std::optional<AdversarialMode> requested_mode = std::nullopt,
        bool explicit_consent = false,
        std::uint64_t now_unix_seconds = 0);

    AdversarialCommandResult Activate(
        const std::string& session_id,
        AdversarialMode mode,
        bool explicit_consent,
        std::uint64_t now_unix_seconds = 0);
    AdversarialCommandResult Exit(std::uint64_t now_unix_seconds = 0);

    bool ConfirmOutLoud(const std::string& session_id, const std::string& text);
    memory::Result<memory::RecordId> AppendSealed(
        memory::MemoryEngine& memory,
        const std::string& session_id,
        const std::string& body,
        const std::string& owner = {},
        const std::string& workspace = {});

    [[nodiscard]] AdversarialState State(std::uint64_t now_unix_seconds = 0) const;
    [[nodiscard]] std::optional<AdversarialMode> ActiveMode(
        std::uint64_t now_unix_seconds = 0) const;
    [[nodiscard]] std::uint64_t CooldownUntil() const noexcept;

private:
    static std::uint64_t Now();
    static std::string NormalizePhrase(const std::string& phrase);
    static bool IsNonblank(const std::string& text);
    static bool IsValidMode(AdversarialMode mode) noexcept;
    AdversarialCommandResult ProcessPhrase(
        const std::string& phrase,
        std::optional<AdversarialMode> requested_mode,
        bool explicit_consent,
        std::uint64_t now_unix_seconds,
        const std::string* confirmed_session_id);
    bool HasConfirmation(const std::string& session_id) const;
    void ConsumeConfirmation(const std::string& session_id);
    void Refresh(std::uint64_t now_unix_seconds) noexcept;

    AdversarialState state_{AdversarialState::Inactive};
    std::optional<AdversarialMode> active_mode_;
    std::uint64_t cooldown_until_unix_seconds_{0};
    std::set<std::string> confirmed_sessions_;
};

} // namespace sovereign::cognitive
