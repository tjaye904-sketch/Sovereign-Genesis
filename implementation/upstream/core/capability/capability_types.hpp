#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sovereign::capability
{

enum class CapabilityError : std::uint8_t
{
    Ok = 0,
    NotFound,
    InvalidArgument,
    StorageFailure,
    NotOpen,
    LockViolation,
};

template <typename T>
struct Result
{
    CapabilityError error{CapabilityError::Ok};
    T value{};
    [[nodiscard]] bool Ok() const noexcept { return error == CapabilityError::Ok; }
};

template <>
struct Result<void>
{
    CapabilityError error{CapabilityError::Ok};
    [[nodiscard]] bool Ok() const noexcept { return error == CapabilityError::Ok; }
    static Result OkRes() { return Result{CapabilityError::Ok}; }
    static Result Err(CapabilityError e) { return Result{e}; }
};

enum class CapabilityLockState : std::uint8_t
{
    Unlocked,
    Locked,
};

enum class EventConsentState : std::uint8_t
{
    NotRequired,
    Granted,
    Denied,
};

struct CapabilityEventEnvelope
{
    std::string event_id;
    std::string correlation_id;
    std::string actor;
    std::string source_node;
    std::string source_workspace;
    std::string capability_id;
    std::string action;
    EventConsentState consent_state{EventConsentState::NotRequired};
    CapabilityLockState lock_state{CapabilityLockState::Locked};
    bool allowed{false};
    std::string reason;
    std::uint64_t unix_seconds{0};
};

[[nodiscard]] inline bool ValidCapabilityEventEnvelope(const CapabilityEventEnvelope& envelope) noexcept
{
    return !envelope.event_id.empty() && !envelope.correlation_id.empty() &&
        !envelope.capability_id.empty() && !envelope.action.empty() &&
        envelope.consent_state != EventConsentState::Denied;
}

struct Capability
{
    std::string id;          // e.g. host.computer_use, model.chat
    std::string description;
    bool enabled{true};
    std::string source;      // seed | scan | operator
    CapabilityLockState lock_state{CapabilityLockState::Locked};
};

} // namespace sovereign::capability
