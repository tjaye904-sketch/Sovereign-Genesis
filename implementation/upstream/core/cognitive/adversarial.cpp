#include "adversarial.hpp"

#include "../memory/memory_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <limits>

namespace sovereign::cognitive
{

std::uint64_t AdversarialEngine::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

std::string AdversarialEngine::NormalizePhrase(const std::string& phrase)
{
    auto first = std::find_if_not(phrase.begin(), phrase.end(), [](unsigned char ch) {
        return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
    });
    auto last = std::find_if_not(phrase.rbegin(), phrase.rend(), [](unsigned char ch) {
        return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
    }).base();

    std::string normalized;
    if (first >= last)
        return normalized;

    normalized.assign(first, last);
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char ch) {
        if (ch >= 'A' && ch <= 'Z')
            return static_cast<char>(ch - 'A' + 'a');
        return static_cast<char>(ch);
    });
    return normalized;
}

bool AdversarialEngine::IsNonblank(const std::string& text)
{
    return std::any_of(text.begin(), text.end(), [](unsigned char ch) {
        return std::isspace(ch) == 0;
    });
}

bool AdversarialEngine::IsValidMode(AdversarialMode mode) noexcept
{
    switch (mode)
    {
    case AdversarialMode::Pressure:
    case AdversarialMode::RedTeam:
    case AdversarialMode::DevilAdvocate:
    case AdversarialMode::StressTest:
        return true;
    }
    return false;
}

void AdversarialEngine::Refresh(std::uint64_t now_unix_seconds) noexcept
{
    if (state_ == AdversarialState::Cooldown &&
        now_unix_seconds >= cooldown_until_unix_seconds_)
    {
        state_ = AdversarialState::Inactive;
        cooldown_until_unix_seconds_ = 0;
    }
}

AdversarialCommandResult AdversarialEngine::ProcessPhrase(
    const std::string& phrase,
    std::optional<AdversarialMode> requested_mode,
    bool explicit_consent,
    std::uint64_t now_unix_seconds)
{
    return ProcessPhrase(
        phrase, requested_mode, explicit_consent, now_unix_seconds, nullptr);
}

AdversarialCommandResult AdversarialEngine::ProcessPhrase(
    const std::string& session_id,
    const std::string& phrase,
    std::optional<AdversarialMode> requested_mode,
    bool explicit_consent,
    std::uint64_t now_unix_seconds)
{
    return ProcessPhrase(
        phrase, requested_mode, explicit_consent, now_unix_seconds, &session_id);
}

AdversarialCommandResult AdversarialEngine::ProcessPhrase(
    const std::string& phrase,
    std::optional<AdversarialMode> requested_mode,
    bool explicit_consent,
    std::uint64_t now_unix_seconds,
    const std::string* confirmed_session_id)
{
    const std::uint64_t now = now_unix_seconds == 0 ? Now() : now_unix_seconds;
    Refresh(now);
    const std::string command = NormalizePhrase(phrase);

    if (command == ExitPhrase)
        return Exit(now);

    if (command != ActivationPhrase)
        return AdversarialCommandResult::Ignored;
    if (state_ == AdversarialState::Active)
        return AdversarialCommandResult::AlreadyActive;
    if (state_ == AdversarialState::Cooldown)
        return AdversarialCommandResult::CooldownActive;
    if (!explicit_consent)
        return AdversarialCommandResult::ConsentRequired;
    if (!requested_mode)
        return AdversarialCommandResult::ModeRequired;
    if (!IsValidMode(*requested_mode))
        return AdversarialCommandResult::InvalidMode;
    if (confirmed_session_id == nullptr ||
        !HasConfirmation(*confirmed_session_id))
        return AdversarialCommandResult::ConsentRequired;

    return Activate(
        *confirmed_session_id, *requested_mode, true, now);
}

AdversarialCommandResult AdversarialEngine::Activate(
    const std::string& session_id,
    AdversarialMode mode,
    bool explicit_consent,
    std::uint64_t now_unix_seconds)
{
    const std::uint64_t now = now_unix_seconds == 0 ? Now() : now_unix_seconds;
    Refresh(now);
    if (state_ == AdversarialState::Active)
        return AdversarialCommandResult::AlreadyActive;
    if (state_ == AdversarialState::Cooldown)
        return AdversarialCommandResult::CooldownActive;
    if (!explicit_consent)
        return AdversarialCommandResult::ConsentRequired;
    if (!IsValidMode(mode))
        return AdversarialCommandResult::InvalidMode;
    if (!HasConfirmation(session_id))
        return AdversarialCommandResult::ConsentRequired;

    state_ = AdversarialState::Active;
    active_mode_ = mode;
    ConsumeConfirmation(session_id);
    return AdversarialCommandResult::Activated;
}

AdversarialCommandResult AdversarialEngine::Exit(
    std::uint64_t now_unix_seconds)
{
    const std::uint64_t now = now_unix_seconds == 0 ? Now() : now_unix_seconds;
    Refresh(now);
    if (state_ == AdversarialState::Cooldown)
        return AdversarialCommandResult::Exited;
    if (state_ != AdversarialState::Active)
        return AdversarialCommandResult::NotActive;

    state_ = AdversarialState::Cooldown;
    active_mode_.reset();
    cooldown_until_unix_seconds_ =
        now > std::numeric_limits<std::uint64_t>::max() - CooldownSeconds
            ? std::numeric_limits<std::uint64_t>::max()
            : now + CooldownSeconds;
    return AdversarialCommandResult::Exited;
}

bool AdversarialEngine::ConfirmOutLoud(
    const std::string& session_id,
    const std::string& text)
{
    if (!IsNonblank(session_id) ||
        text != OutLoudConfirmationPhrase)
        return false;

    confirmed_sessions_.insert(session_id);
    return true;
}

memory::Result<memory::RecordId> AdversarialEngine::AppendSealed(
    memory::MemoryEngine& memory_engine,
    const std::string& session_id,
    const std::string& body,
    const std::string& owner,
    const std::string& workspace)
{
    memory::Result<memory::RecordId> result;
    if (!IsNonblank(session_id) || !IsNonblank(body))
    {
        result.error = memory::MemoryError::InvalidArgument;
        return result;
    }
    if (!HasConfirmation(session_id))
    {
        result.error = memory::MemoryError::ConsentRequired;
        return result;
    }

    memory::MemoryRecord record;
    record.body = body;
    record.metadata.owner = IsNonblank(owner) ? owner : session_id;
    record.metadata.workspace = workspace;
    record.metadata.provenance = "adversarial-out-loud-release";
    record.metadata.retention_class = memory::RetentionClass::AdversarialSealed;
    record.metadata.consent_basis = "adversarial-session:" + session_id;
    record.metadata.access_scope = "owner-only";
    record.metadata.deletion_behavior = "delete-on-consent-revocation";
    record.metadata.consent_state = memory::MemoryConsentState::Granted;

    result = memory_engine.Append(record);
    if (result.Ok())
        ConsumeConfirmation(session_id);
    return result;
}

bool AdversarialEngine::HasConfirmation(const std::string& session_id) const
{
    return confirmed_sessions_.find(session_id) != confirmed_sessions_.end();
}

void AdversarialEngine::ConsumeConfirmation(const std::string& session_id)
{
    confirmed_sessions_.erase(session_id);
}

AdversarialState AdversarialEngine::State(std::uint64_t now_unix_seconds) const
{
    const std::uint64_t now = now_unix_seconds == 0 ? Now() : now_unix_seconds;
    if (state_ == AdversarialState::Cooldown &&
        now >= cooldown_until_unix_seconds_)
        return AdversarialState::Inactive;
    return state_;
}

std::optional<AdversarialMode> AdversarialEngine::ActiveMode(
    std::uint64_t now_unix_seconds) const
{
    if (State(now_unix_seconds) != AdversarialState::Active)
        return std::nullopt;
    return active_mode_;
}

std::uint64_t AdversarialEngine::CooldownUntil() const noexcept
{
    return cooldown_until_unix_seconds_;
}

} // namespace sovereign::cognitive
