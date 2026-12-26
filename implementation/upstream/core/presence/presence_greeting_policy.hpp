#pragma once

#include <cstdint>

namespace sovereign::presence
{

enum class PresenceGreetingBlockReason : std::uint8_t
{
    None = 0,
    Disabled = 1,
    InvalidConfiguration = 2,
    InvalidContext = 3,
    NoVisualActivity = 4,
    CameraCapabilityDenied = 5,
    CameraPermissionMissing = 6,
    QuietHours = 7,
    ConversationActive = 8,
    UserNotIdle = 9,
    DailyLimitReached = 10,
    CooldownActive = 11,
    OwnerPresenceUnverified = 12
};

struct PresenceGreetingConfig
{
    // Disabled by default. The Owner must explicitly opt in at runtime.
    bool enabled{false};
    std::uint16_t quiet_hours_start_minute{22U * 60U};
    std::uint16_t quiet_hours_end_minute{8U * 60U};
    std::uint32_t maximum_greetings_per_local_day{2};
    std::uint64_t cooldown_seconds{2U * 60U * 60U};
    std::uint64_t minimum_idle_seconds{5U * 60U};
};

struct PresenceGreetingContext
{
    bool visual_activity_detected{false};
    bool owner_face_verified{false};
    bool camera_capability_enabled{false};
    bool camera_permission_granted{false};
    bool conversation_active{false};
    std::uint64_t now_unix_seconds{0};
    std::uint64_t last_user_activity_unix_seconds{0};
    std::uint64_t last_greeting_unix_seconds{0};
    std::uint32_t greetings_today{0};
    std::uint16_t local_minute_of_day{0};
};

struct PresenceGreetingDecision
{
    bool allowed{false};
    PresenceGreetingBlockReason reason{PresenceGreetingBlockReason::None};
};

// This gate requires a separately validated, current Owner face session plus
// a non-identifying visual-activity signal before a neutral inquiry. It cannot
// authorize tools, host actions, identity claims, or memory writes.
class PresenceGreetingPolicy
{
public:
    explicit PresenceGreetingPolicy(PresenceGreetingConfig config = {});

    [[nodiscard]] bool Ready() const noexcept;
    [[nodiscard]] PresenceGreetingDecision Evaluate(
        const PresenceGreetingContext& context) const noexcept;

private:
    [[nodiscard]] bool IsQuietHours(std::uint16_t minute_of_day) const noexcept;

    PresenceGreetingConfig config_;
    bool ready_{false};
};

} // namespace sovereign::presence
