#include "presence_greeting_policy.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>

using namespace sovereign::presence;

namespace
{
PresenceGreetingContext AllowedContext()
{
    PresenceGreetingContext context;
    context.visual_activity_detected = true;
    context.owner_face_verified = true;
    context.camera_capability_enabled = true;
    context.camera_permission_granted = true;
    context.conversation_active = false;
    context.now_unix_seconds = 100000;
    context.last_user_activity_unix_seconds = 99000;
    context.last_greeting_unix_seconds = 0;
    context.greetings_today = 0;
    context.local_minute_of_day = 9U * 60U;
    return context;
}

PresenceGreetingPolicy EnabledPolicy()
{
    PresenceGreetingConfig config;
    config.enabled = true;
    config.quiet_hours_start_minute = 22U * 60U;
    config.quiet_hours_end_minute = 8U * 60U;
    config.maximum_greetings_per_local_day = 2;
    config.cooldown_seconds = 7200;
    config.minimum_idle_seconds = 300;
    return PresenceGreetingPolicy(config);
}
} // namespace

int main()
{
    PresenceGreetingContext context = AllowedContext();

    PresenceGreetingPolicy default_policy;
    assert(default_policy.Ready());
    assert(default_policy.Evaluate(context).reason == PresenceGreetingBlockReason::Disabled);

    const auto policy = EnabledPolicy();
    assert(policy.Ready());
    assert(policy.Evaluate(context).allowed);

    auto blocked = context;
    blocked.visual_activity_detected = false;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::NoVisualActivity);

    blocked = context;
    blocked.owner_face_verified = false;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::OwnerPresenceUnverified);

    blocked = context;
    blocked.camera_capability_enabled = false;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::CameraCapabilityDenied);

    blocked = context;
    blocked.camera_permission_granted = false;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::CameraPermissionMissing);

    blocked = context;
    blocked.conversation_active = true;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::ConversationActive);

    blocked = context;
    blocked.local_minute_of_day = 22U * 60U;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::QuietHours);

    blocked = context;
    blocked.local_minute_of_day = 7U * 60U + 59U;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::QuietHours);

    blocked = context;
    blocked.local_minute_of_day = 8U * 60U;
    assert(policy.Evaluate(blocked).allowed);

    blocked = context;
    blocked.last_user_activity_unix_seconds =
        blocked.now_unix_seconds - 299;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::UserNotIdle);

    blocked = context;
    blocked.greetings_today = 2;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::DailyLimitReached);

    blocked = context;
    blocked.last_greeting_unix_seconds =
        blocked.now_unix_seconds - 7199;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::CooldownActive);

    blocked = context;
    blocked.last_greeting_unix_seconds =
        blocked.now_unix_seconds - 7200;
    assert(policy.Evaluate(blocked).allowed);

    blocked = context;
    blocked.now_unix_seconds = 0;
    assert(policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::InvalidContext);

    PresenceGreetingConfig invalid_config;
    invalid_config.enabled = true;
    invalid_config.quiet_hours_start_minute = 600;
    invalid_config.quiet_hours_end_minute = 600;
    PresenceGreetingPolicy invalid_policy(invalid_config);
    assert(!invalid_policy.Ready());
    assert(invalid_policy.Evaluate(context).reason ==
           PresenceGreetingBlockReason::InvalidConfiguration);

    PresenceGreetingConfig daytime_quiet;
    daytime_quiet.enabled = true;
    daytime_quiet.quiet_hours_start_minute = 9U * 60U;
    daytime_quiet.quiet_hours_end_minute = 17U * 60U;
    PresenceGreetingPolicy daytime_policy(daytime_quiet);
    blocked = context;
    blocked.local_minute_of_day = 12U * 60U;
    assert(daytime_policy.Evaluate(blocked).reason == PresenceGreetingBlockReason::QuietHours);
    blocked.local_minute_of_day = 8U * 60U + 59U;
    assert(daytime_policy.Evaluate(blocked).allowed);

    std::cout << "presence_greeting_policy_smoke_test: PASS "
                 "(default-off opt-in, camera capability/permission, overnight and daytime "
                 "quiet hours, active conversation, idle threshold, daily limit, cooldown, "
                 "and invalid-context fail-closed behavior)\n";
    return 0;
}
