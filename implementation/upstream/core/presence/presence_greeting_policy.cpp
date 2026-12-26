#include "presence_greeting_policy.hpp"

namespace sovereign::presence
{

PresenceGreetingPolicy::PresenceGreetingPolicy(PresenceGreetingConfig config)
    : config_(config)
{
    ready_ = config_.quiet_hours_start_minute < 1440 &&
             config_.quiet_hours_end_minute < 1440 &&
             config_.quiet_hours_start_minute != config_.quiet_hours_end_minute &&
             config_.maximum_greetings_per_local_day > 0 &&
             config_.cooldown_seconds > 0 &&
             config_.minimum_idle_seconds > 0;
}

bool PresenceGreetingPolicy::Ready() const noexcept
{
    return ready_;
}

bool PresenceGreetingPolicy::IsQuietHours(std::uint16_t minute_of_day) const noexcept
{
    if (config_.quiet_hours_start_minute < config_.quiet_hours_end_minute)
    {
        return minute_of_day >= config_.quiet_hours_start_minute &&
               minute_of_day < config_.quiet_hours_end_minute;
    }

    return minute_of_day >= config_.quiet_hours_start_minute ||
           minute_of_day < config_.quiet_hours_end_minute;
}

PresenceGreetingDecision PresenceGreetingPolicy::Evaluate(
    const PresenceGreetingContext& context) const noexcept
{
    if (!ready_)
        return {false, PresenceGreetingBlockReason::InvalidConfiguration};

    if (!config_.enabled)
        return {false, PresenceGreetingBlockReason::Disabled};

    if (context.now_unix_seconds == 0 ||
        context.local_minute_of_day >= 1440 ||
        context.last_user_activity_unix_seconds > context.now_unix_seconds ||
        context.last_greeting_unix_seconds > context.now_unix_seconds)
        return {false, PresenceGreetingBlockReason::InvalidContext};

    if (!context.visual_activity_detected)
        return {false, PresenceGreetingBlockReason::NoVisualActivity};

    if (!context.owner_face_verified)
        return {false, PresenceGreetingBlockReason::OwnerPresenceUnverified};

    if (!context.camera_capability_enabled)
        return {false, PresenceGreetingBlockReason::CameraCapabilityDenied};

    if (!context.camera_permission_granted)
        return {false, PresenceGreetingBlockReason::CameraPermissionMissing};

    if (context.conversation_active)
        return {false, PresenceGreetingBlockReason::ConversationActive};

    if (IsQuietHours(context.local_minute_of_day))
        return {false, PresenceGreetingBlockReason::QuietHours};

    if (context.last_user_activity_unix_seconds == 0 ||
        context.now_unix_seconds - context.last_user_activity_unix_seconds <
            config_.minimum_idle_seconds)
        return {false, PresenceGreetingBlockReason::UserNotIdle};

    if (context.greetings_today >= config_.maximum_greetings_per_local_day)
        return {false, PresenceGreetingBlockReason::DailyLimitReached};

    if (context.last_greeting_unix_seconds != 0 &&
        context.now_unix_seconds - context.last_greeting_unix_seconds <
            config_.cooldown_seconds)
        return {false, PresenceGreetingBlockReason::CooldownActive};

    return {true, PresenceGreetingBlockReason::None};
}

} // namespace sovereign::presence
