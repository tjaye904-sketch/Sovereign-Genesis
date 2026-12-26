#include "presence_chat_service.hpp"

#include "sovereign_host.hpp"
#include "../../core/audit/audit_types.hpp"
#include "../../core/model_router/model_router_types.hpp"
#include "../../core/common/principal_id.hpp"

#include <openssl/crypto.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <ctime>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>

namespace sovereign::daemon
{
namespace
{
constexpr std::size_t kMaximumPromptBytes = 1800;

struct IdentitySessionIdWiper
{
    sovereign::identity::Session& session;
    ~IdentitySessionIdWiper()
    {
        OPENSSL_cleanse(session.id.bytes.data(), session.id.bytes.size());
    }
};
constexpr std::size_t kMaximumResponseBytes = 6000;
constexpr std::size_t kMaximumQueuedJobs = 4;

std::uint64_t NowUnixSeconds()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

bool CurrentLocalClock(std::uint64_t unix_seconds, std::uint16_t& minute_of_day,
                       std::uint32_t& day_key)
{
    const auto timestamp = static_cast<std::time_t>(unix_seconds);
    std::tm local{};
    if (localtime_r(&timestamp, &local) == nullptr || local.tm_hour < 0 ||
        local.tm_hour > 23 || local.tm_min < 0 || local.tm_min > 59)
        return false;
    minute_of_day = static_cast<std::uint16_t>(local.tm_hour * 60 + local.tm_min);
    day_key = static_cast<std::uint32_t>((local.tm_year + 1900) * 366 + local.tm_yday);
    return true;
}

const char* GreetingBlockReasonName(sovereign::presence::PresenceGreetingBlockReason reason)
{
    using sovereign::presence::PresenceGreetingBlockReason;
    switch (reason)
    {
    case PresenceGreetingBlockReason::None: return "none";
    case PresenceGreetingBlockReason::Disabled: return "disabled";
    case PresenceGreetingBlockReason::InvalidConfiguration: return "invalid_configuration";
    case PresenceGreetingBlockReason::InvalidContext: return "invalid_context";
    case PresenceGreetingBlockReason::NoVisualActivity: return "no_visual_activity";
    case PresenceGreetingBlockReason::CameraCapabilityDenied: return "camera_capability_denied";
    case PresenceGreetingBlockReason::CameraPermissionMissing: return "camera_permission_missing";
    case PresenceGreetingBlockReason::QuietHours: return "quiet_hours";
    case PresenceGreetingBlockReason::ConversationActive: return "conversation_active";
    case PresenceGreetingBlockReason::UserNotIdle: return "user_not_idle";
    case PresenceGreetingBlockReason::DailyLimitReached: return "daily_limit_reached";
    case PresenceGreetingBlockReason::CooldownActive: return "cooldown_active";
    case PresenceGreetingBlockReason::OwnerPresenceUnverified: return "owner_presence_unverified";
    }
    return "unknown";
}

std::string LowerAscii(std::string_view value)
{
    std::string result;
    result.reserve(value.size());
    for (const unsigned char ch : value)
        result.push_back(static_cast<char>(std::tolower(ch)));
    return result;
}

std::string TrimAscii(std::string value)
{
    std::size_t begin = 0;
    while (begin < value.size() &&
           std::isspace(static_cast<unsigned char>(value[begin])) != 0)
        ++begin;
    std::size_t end = value.size();
    while (end > begin &&
           std::isspace(static_cast<unsigned char>(value[end - 1])) != 0)
        --end;
    return value.substr(begin, end - begin);
}

struct HeadingMatch
{
    std::size_t line_start{0};
    std::size_t after_heading{0};
};

std::optional<HeadingMatch> FindHeadingLine(
    std::string_view text, std::initializer_list<std::string_view> headings)
{
    std::size_t line_start = 0;
    while (line_start <= text.size())
    {
        const auto newline = text.find('\n', line_start);
        const auto line_end = newline == std::string_view::npos ? text.size() : newline;
        std::size_t content_start = line_start;
        while (content_start < line_end &&
               std::isspace(static_cast<unsigned char>(text[content_start])) != 0)
            ++content_start;
        while (content_start < line_end &&
               (text[content_start] == '#' || text[content_start] == '*' ||
                text[content_start] == '>'))
            ++content_start;
        while (content_start < line_end &&
               std::isspace(static_cast<unsigned char>(text[content_start])) != 0)
            ++content_start;

        const auto line = text.substr(content_start, line_end - content_start);
        const auto lower_line = LowerAscii(line);
        for (const auto heading : headings)
        {
            if (lower_line == heading)
                return HeadingMatch{line_start, newline == std::string_view::npos
                    ? line_end : line_end + 1};
            if (lower_line.starts_with(heading))
            {
                const auto colon = content_start + heading.size();
                if (colon < line_end && text[colon] == ':')
                {
                    std::size_t after = colon + 1;
                    while (after < line_end &&
                           std::isspace(static_cast<unsigned char>(text[after])) != 0)
                        ++after;
                    return HeadingMatch{line_start, after};
                }
            }
        }

        if (newline == std::string_view::npos)
            break;
        line_start = newline + 1;
    }
    return std::nullopt;
}

std::optional<std::string> RemoveTaggedReasoningBlocks(std::string content)
{
    constexpr std::pair<std::string_view, std::string_view> tags[] = {
        {"<think", "</think>"},
        {"<analysis", "</analysis>"},
        {"<reasoning", "</reasoning>"},
    };
    for (const auto& [opening, closing] : tags)
    {
        auto lower = LowerAscii(content);
        while (true)
        {
            const auto open = lower.find(opening);
            const auto stray_close = lower.find(closing);
            if (open == std::string::npos)
            {
                if (stray_close != std::string::npos)
                    return std::nullopt;
                break;
            }
            const auto opening_end = lower.find('>', open + opening.size());
            if (opening_end == std::string::npos)
                return std::nullopt;
            const auto close = lower.find(closing, opening_end + 1);
            if (close == std::string::npos)
                return std::nullopt;
            content.erase(open, close + closing.size() - open);
            lower = LowerAscii(content);
        }
    }
    return content;
}
} // namespace

std::optional<std::string> SanitizePresenceChatResponse(
    std::string content, std::string_view finish_reason)
{
    const auto finish = LowerAscii(finish_reason);
    if (finish == "length" || finish == "max_tokens" || finish == "max_token")
        return std::nullopt;

    auto without_tagged_reasoning = RemoveTaggedReasoningBlocks(std::move(content));
    if (!without_tagged_reasoning)
        return std::nullopt;
    content = TrimAscii(std::move(*without_tagged_reasoning));
    if (content.empty())
        return std::nullopt;

    const std::initializer_list<std::string_view> reasoning_headings = {
        "thinking process", "thinking", "analysis", "reasoning",
        "chain of thought", "internal reasoning", "scratchpad", "deliberation"
    };
    const auto reasoning = FindHeadingLine(content, reasoning_headings);
    if (reasoning)
    {
        const std::string_view after_reasoning(content.data() + reasoning->line_start,
                                               content.size() - reasoning->line_start);
        const auto final = FindHeadingLine(after_reasoning, {"final answer", "final", "answer"});
        if (!final)
            return std::nullopt;
        content = content.substr(reasoning->line_start + final->after_heading);
    }
    else
    {
        const auto final = FindHeadingLine(content, {"final answer", "final", "answer"});
        if (final && final->line_start == 0)
            content = content.substr(final->after_heading);
    }

    content = TrimAscii(std::move(content));
    if (content.empty() || content.size() > kMaximumResponseBytes ||
        FindHeadingLine(content, reasoning_headings).has_value())
        return std::nullopt;
    return content;
}

PresenceChatService::PresenceChatService(
    sovereign::product::SovereignHost& host,
    sovereign::presence::PresenceGreetingConfig greeting_config)
    : host_(host), greeting_config_(greeting_config),
      last_user_activity_unix_seconds_(NowUnixSeconds()),
      worker_([this](std::stop_token stop) { Worker(stop); })
{
    // Runtime opt-in is deliberately volatile and always starts disabled.
    greeting_config_.enabled = false;
    std::uint16_t local_minute = 0;
    if (!CurrentLocalClock(last_user_activity_unix_seconds_, local_minute, local_day_key_))
        local_day_key_ = 0;
}

PresenceChatService::~PresenceChatService()
{
    {
        std::lock_guard lock(mutex_);
        shutting_down_ = true;
        OPENSSL_cleanse(owner_face_presence_session_id_.data(),
                        owner_face_presence_session_id_.size());
        owner_face_presence_session_bound_ = false;
        owner_face_presence_expires_at_unix_seconds_ = 0;
    }
    worker_.request_stop();
    condition_.notify_all();
}

std::string PresenceChatService::JsonEscape(const std::string& value)
{
    std::string out;
    out.reserve(value.size() + 8);
    for (const unsigned char ch : value)
    {
        switch (ch)
        {
        case '"':
            out.push_back(static_cast<char>(92));
            out.push_back('"');
            break;
        case '\\':
            out.push_back(static_cast<char>(92));
            out.push_back(static_cast<char>(92));
            break;
        case '\n':
            out.push_back(static_cast<char>(92));
            out.push_back('n');
            break;
        case '\r':
            out.push_back(static_cast<char>(92));
            out.push_back('r');
            break;
        case '\t':
            out.push_back(static_cast<char>(92));
            out.push_back('t');
            break;
        default:
            if (ch < 0x20)
                out += ' ';
            else
                out += static_cast<char>(ch);
        }
    }
    return out;
}

std::string PresenceChatService::Error(const std::string& code)
{
    return std::string(R"({"ok":false,"error":")") + JsonEscape(code) + R"("})";
}

std::string PresenceChatService::Submit(const std::string& prompt)
{
    return SubmitInternal(prompt, true);
}

std::string PresenceChatService::SubmitInternal(
    const std::string& prompt, bool owner_initiated, bool require_idle)
{
    if (prompt.empty() || prompt.size() > kMaximumPromptBytes ||
        prompt.find('\0') != std::string::npos)
        return Error("invalid_presence_prompt");

    std::string job_id;
    {
        std::lock_guard lock(mutex_);
        const auto steady_now = std::chrono::steady_clock::now();
        for (auto it = jobs_.begin(); it != jobs_.end();)
        {
            if (steady_now - it->second.created_at > std::chrono::minutes(5))
                it = jobs_.erase(it);
            else
                ++it;
        }
        queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [this](const std::string& queued_id) {
            return jobs_.find(queued_id) == jobs_.end();
        }), queue_.end());
        if (require_idle && !jobs_.empty())
            return Error("presence_conversation_active");
        const auto now_unix = NowUnixSeconds();
        if (require_idle && (last_user_activity_unix_seconds_ == 0 ||
            now_unix < last_user_activity_unix_seconds_ ||
            now_unix - last_user_activity_unix_seconds_ < greeting_config_.minimum_idle_seconds))
            return Error("presence_user_active");
        if (shutting_down_ || jobs_.size() >= kMaximumQueuedJobs)
            return Error("presence_queue_full");

        job_id = std::to_string(next_id_++);
        sovereign::audit::AuditEntry audit;
        audit.unix_seconds = now_unix;
        audit.category = "presence";
        audit.action = owner_initiated ? "chat.requested" : "greeting.requested";
        audit.subject = "desktop-presence";
        audit.detail = "job=" + job_id + " prompt_bytes=" +
            std::to_string(prompt.size()) + " source=" +
            (owner_initiated ? "owner_chat" : "visual_activity") +
            " tools=none memory_write=false";
        if (!host_.Audit().Append(audit).Ok())
            return Error("presence_audit_unavailable");

        Job job;
        job.id = job_id;
        job.prompt = prompt;
        job.prompt_bytes = prompt.size();
        job.created_at = std::chrono::steady_clock::now();
        jobs_.emplace(job_id, std::move(job));
        queue_.push_back(job_id);
        if (owner_initiated)
            last_user_activity_unix_seconds_ = now_unix;
    }
    condition_.notify_one();

    return std::string(R"({"ok":true,"job_id":")") + job_id +
        R"(","state":"queued"})";
}

std::string PresenceChatService::Poll(const std::string& job_id)
{
    if (job_id.empty() || job_id.size() > 20 ||
        !std::all_of(job_id.begin(), job_id.end(), [](unsigned char ch) {
            return ch >= '0' && ch <= '9';
        }))
        return Error("invalid_presence_job_id");

    std::lock_guard lock(mutex_);
    const auto found = jobs_.find(job_id);
    if (found == jobs_.end())
        return Error("presence_job_not_found");
    last_user_activity_unix_seconds_ = NowUnixSeconds();

    if (std::chrono::steady_clock::now() - found->second.created_at > std::chrono::minutes(5))
    {
        jobs_.erase(found);
        return Error("presence_job_expired");
    }

    const auto& job = found->second;
    if (job.state == "queued" || job.state == "running")
        return std::string(R"({"ok":true,"job_id":")") + job.id +
            R"(","state":")" + job.state + R"("})";

    sovereign::audit::AuditEntry audit;
    audit.unix_seconds = NowUnixSeconds();
    audit.category = "presence";
    audit.action = job.state == "completed" ? "chat.completed" : "chat.failed";
    audit.subject = "desktop-presence";
    audit.detail = "job=" + job.id + " prompt_bytes=" +
        std::to_string(job.prompt_bytes) + " response_bytes=" +
        std::to_string(job.content.size()) + " model=" + job.model +
        " tools=none memory_write=false";
    if (!host_.Audit().Append(audit).Ok())
        return Error("presence_audit_unavailable");

    std::ostringstream out;
    if (job.state == "completed")
    {
        out << R"({"ok":true,"job_id":")" << JsonEscape(job.id)
            << R"(","state":"completed","model":")" << JsonEscape(job.model)
            << R"(","content":")" << JsonEscape(job.content)
            << R"(","memory_written":false,"tools_executed":0})";
    }
    else
    {
        out << R"({"ok":false,"job_id":")" << JsonEscape(job.id)
            << R"(","state":"failed","error":")" << JsonEscape(job.error) << R"("})";
    }
    jobs_.erase(found);
    return out.str();
}

std::string PresenceChatService::CheckVisualPresenceCapability()
{
    if (!host_.Gate().Require("host.camera").allowed)
        return Error("camera_capability_denied");
    return R"({"ok":true,"allowed":true})";
}

void PresenceChatService::ClearOwnerFacePresenceLocked(const std::string& reason)
{
    bool was_bound = false;
    {
        std::lock_guard lock(mutex_);
        was_bound = owner_face_presence_session_bound_;
        OPENSSL_cleanse(owner_face_presence_session_id_.data(),
                        owner_face_presence_session_id_.size());
        owner_face_presence_session_bound_ = false;
        owner_face_presence_expires_at_unix_seconds_ = 0;
    }
    if (was_bound && !reason.empty())
    {
        sovereign::audit::AuditEntry audit;
        audit.unix_seconds = NowUnixSeconds();
        audit.category = "presence";
        audit.action = "owner_face_presence.invalidated";
        audit.subject = "desktop-presence";
        audit.detail = "method=local_face;reason=" + reason;
        static_cast<void>(host_.Audit().Append(audit));
    }
}

PresenceChatService::OwnerPresenceStatus
PresenceChatService::ValidateOwnerFacePresenceLocked()
{
    OwnerPresenceStatus status;
    std::array<std::uint8_t, 16> session_bytes{};
    {
        std::lock_guard lock(mutex_);
        if (!visual_presence_opted_in_ || !portal_permission_confirmed_)
        {
            status.reason = "visual_presence_disabled";
            return status;
        }
        if (!owner_face_presence_session_bound_)
        {
            status.reason = "owner_presence_unverified";
            return status;
        }
        if (owner_face_presence_expires_at_unix_seconds_ <= NowUnixSeconds())
        {
            status.reason = "owner_face_verification_expired";
        }
        else
        {
            session_bytes = owner_face_presence_session_id_;
        }
    }

    if (!status.reason.empty())
    {
        ClearOwnerFacePresenceLocked(status.reason);
        return status;
    }

    sovereign::SessionId session_id{};
    session_id.bytes = session_bytes;
    OPENSSL_cleanse(session_bytes.data(), session_bytes.size());
    auto validated_session = host_.Identity().ValidateSession(session_id);
    OPENSSL_cleanse(session_id.bytes.data(), session_id.bytes.size());
    if (!validated_session.Ok())
    {
        status.reason = "owner_face_session_invalid";
        ClearOwnerFacePresenceLocked(status.reason);
        return status;
    }
    IdentitySessionIdWiper validated_session_wiper{validated_session.value};

    const auto owner = host_.Identity().GetOwnerForRecovery();
    if (!owner.Ok())
    {
        status.reason = "owner_principal_unavailable";
        ClearOwnerFacePresenceLocked(status.reason);
        return status;
    }

    const auto decision = sovereign::presence::EvaluateOwnerFacePresenceSession(
        validated_session.value, owner.value, NowUnixSeconds());
    if (!decision.allowed)
    {
        status.reason = decision.reason ==
                sovereign::presence::OwnerFacePresenceBlockReason::VerificationExpired
            ? "owner_face_verification_expired" : "owner_face_session_rejected";
        ClearOwnerFacePresenceLocked(status.reason);
        return status;
    }

    if (!host_.Gate().Require("host.camera").allowed)
    {
        status.reason = "camera_capability_denied";
        ClearOwnerFacePresenceLocked(status.reason);
        return status;
    }

    status.active = true;
    status.expires_at_unix_seconds = decision.expires_at_unix_seconds;
    return status;
}

std::string PresenceChatService::BindOwnerFacePresenceSession(std::string session_id_hex)
{
    struct StringWiper
    {
        std::string& value;
        ~StringWiper()
        {
            if (!value.empty())
                OPENSSL_cleanse(value.data(), value.size());
        }
    } session_wiper{session_id_hex};

    std::lock_guard visual_lock(visual_presence_mutex_);
    sovereign::SessionId session_id{};
    if (!sovereign::FromHex(session_id_hex, session_id.bytes))
        return Error("invalid_owner_face_presence_session");
    if (!host_.OwnerFaceVerificationReady())
    {
        OPENSSL_cleanse(session_id.bytes.data(), session_id.bytes.size());
        return Error("owner_face_provider_unavailable");
    }
    if (!host_.Gate().Require("host.camera").allowed)
    {
        OPENSSL_cleanse(session_id.bytes.data(), session_id.bytes.size());
        return Error("camera_capability_denied");
    }

    auto validated_session = host_.Identity().ValidateSession(session_id);
    if (!validated_session.Ok())
    {
        OPENSSL_cleanse(session_id.bytes.data(), session_id.bytes.size());
        return Error("owner_face_presence_session_invalid");
    }
    IdentitySessionIdWiper validated_session_wiper{validated_session.value};
    const auto owner = host_.Identity().GetOwnerForRecovery();
    if (!owner.Ok())
    {
        OPENSSL_cleanse(session_id.bytes.data(), session_id.bytes.size());
        return Error("owner_principal_unavailable");
    }
    const auto decision = sovereign::presence::EvaluateOwnerFacePresenceSession(
        validated_session.value, owner.value, NowUnixSeconds());
    if (!decision.allowed)
    {
        OPENSSL_cleanse(session_id.bytes.data(), session_id.bytes.size());
        return Error("owner_face_presence_session_rejected");
    }

    {
        std::lock_guard lock(mutex_);
        if (shutting_down_ || !visual_presence_opted_in_ || !portal_permission_confirmed_)
        {
            OPENSSL_cleanse(session_id.bytes.data(), session_id.bytes.size());
            return Error("presence_visual_disabled");
        }
    }

    ClearOwnerFacePresenceLocked("replaced_by_new_face_verification");
    sovereign::audit::AuditEntry audit;
    audit.unix_seconds = NowUnixSeconds();
    audit.category = "presence";
    audit.action = "owner_face_presence.bound";
    audit.subject = "desktop-presence";
    audit.detail = "method=local_face;credential_id=" +
        validated_session.value.auth_credential_id + " expires_at=" +
        std::to_string(decision.expires_at_unix_seconds);
    if (!host_.Audit().Append(audit).Ok())
    {
        OPENSSL_cleanse(session_id.bytes.data(), session_id.bytes.size());
        return Error("presence_audit_unavailable");
    }

    {
        std::lock_guard lock(mutex_);
        owner_face_presence_session_id_ = session_id.bytes;
        owner_face_presence_session_bound_ = true;
        owner_face_presence_expires_at_unix_seconds_ = decision.expires_at_unix_seconds;
    }
    OPENSSL_cleanse(session_id.bytes.data(), session_id.bytes.size());
    return std::string(R"({"ok":true,"active":true,"expires_at":)") +
        std::to_string(decision.expires_at_unix_seconds) + "}";
}

std::string PresenceChatService::CheckOwnerFacePresence()
{
    std::lock_guard visual_lock(visual_presence_mutex_);
    const auto status = ValidateOwnerFacePresenceLocked();
    return std::string(R"({"ok":true,"active":)") +
        (status.active ? "true" : "false") +
        R"(,"expires_at":)" + std::to_string(status.expires_at_unix_seconds) +
        R"(,"reason":")" + JsonEscape(status.reason) + R"("})";
}

std::string PresenceChatService::SetVisualPresenceEnabled(
    bool enabled, bool portal_permission_confirmed)
{
    std::lock_guard visual_lock(visual_presence_mutex_);
    if (!enabled)
    {
        {
            std::lock_guard lock(mutex_);
            visual_presence_opted_in_ = false;
            portal_permission_confirmed_ = false;
        }
        ClearOwnerFacePresenceLocked("visual_presence_disabled");
        sovereign::audit::AuditEntry audit;
        audit.unix_seconds = NowUnixSeconds();
        audit.category = "presence";
        audit.action = "visual_presence.disabled";
        audit.subject = "desktop-presence";
        audit.detail = "runtime_opt_in=false camera_permission=false";
        if (!host_.Audit().Append(audit).Ok())
            return Error("presence_audit_unavailable");
        return R"({"ok":true,"enabled":false})";
    }

    if (!portal_permission_confirmed)
        return Error("camera_permission_required");
    if (!host_.Gate().Require("host.camera").allowed)
        return Error("camera_capability_denied");

    auto config = greeting_config_;
    config.enabled = true;
    if (!sovereign::presence::PresenceGreetingPolicy(config).Ready())
        return Error("presence_greeting_policy_invalid");

    sovereign::audit::AuditEntry audit;
    audit.unix_seconds = NowUnixSeconds();
    audit.category = "presence";
    audit.action = "visual_presence.enabled";
    audit.subject = "desktop-presence";
    audit.detail = "runtime_opt_in=true source=desktop_camera_portal permission_confirmed=true";

    ClearOwnerFacePresenceLocked("new_visual_presence_session");
    {
        std::lock_guard lock(mutex_);
        if (shutting_down_)
            return Error("presence_chat_unavailable");
        if (!host_.Audit().Append(audit).Ok())
            return Error("presence_audit_unavailable");
        visual_presence_opted_in_ = true;
        portal_permission_confirmed_ = true;
        last_user_activity_unix_seconds_ = NowUnixSeconds();
    }
    return R"({"ok":true,"enabled":true})";
}

std::string PresenceChatService::SubmitVisualActivityGreeting(bool activity_detected)
{
    if (!activity_detected)
        return Error("no_visual_activity");

    std::lock_guard visual_lock(visual_presence_mutex_);
    {
        std::lock_guard lock(mutex_);
        if (!visual_presence_opted_in_ || !portal_permission_confirmed_)
            return Error("presence_greeting_disabled");
    }
    const auto owner_presence = ValidateOwnerFacePresenceLocked();
    if (!owner_presence.active)
    {
        if (owner_presence.reason == "visual_presence_disabled")
            return Error("presence_greeting_disabled");
        if (owner_presence.reason == "camera_capability_denied")
            return Error("camera_capability_denied");
        return Error("presence_greeting_suppressed_owner_presence_unverified");
    }

    const auto now = NowUnixSeconds();
    std::uint16_t local_minute = 0;
    std::uint32_t day_key = 0;
    if (!CurrentLocalClock(now, local_minute, day_key))
        return Error("presence_local_clock_unavailable");

    auto config = greeting_config_;
    config.enabled = true;
    const sovereign::presence::PresenceGreetingPolicy policy(config);
    if (!policy.Ready())
        return Error("presence_greeting_policy_invalid");

    std::uint64_t previous_last_greeting = 0;
    std::uint32_t previous_greetings_today = 0;
    {
        std::lock_guard lock(mutex_);
        if (!visual_presence_opted_in_ || !portal_permission_confirmed_)
            return Error("presence_greeting_disabled");
        if (day_key != local_day_key_)
        {
            local_day_key_ = day_key;
            greetings_today_ = 0;
        }

        sovereign::presence::PresenceGreetingContext context;
        context.visual_activity_detected = true;
        context.owner_face_verified = owner_presence.active;
        context.camera_capability_enabled = true;
        context.camera_permission_granted = portal_permission_confirmed_;
        context.conversation_active = !jobs_.empty() || !queue_.empty();
        context.now_unix_seconds = now;
        context.last_user_activity_unix_seconds = last_user_activity_unix_seconds_;
        context.last_greeting_unix_seconds = last_greeting_unix_seconds_;
        context.greetings_today = greetings_today_;
        context.local_minute_of_day = local_minute;

        const auto decision = policy.Evaluate(context);
        if (!decision.allowed)
            return Error(std::string("presence_greeting_suppressed_") +
                         GreetingBlockReasonName(decision.reason));

        previous_last_greeting = last_greeting_unix_seconds_;
        previous_greetings_today = greetings_today_;
        last_greeting_unix_seconds_ = now;
        ++greetings_today_;
    }

    const std::string prompt =
        "Send a brief, neutral greeting and ask whether assistance would be useful. "
        "A current Core-validated Owner face-verification session is active, but "
        "the visual-activity signal itself does not identify anyone. "
        "Do not claim the Owner is present, identify anyone, infer mood or intent, "
        "mention surveillance, initiate tasks, use tools, or write persistent memory.";
    const auto response = SubmitInternal(prompt, false, true);
    if (response.find(R"("ok":true)") == std::string::npos)
    {
        std::lock_guard lock(mutex_);
        if (last_greeting_unix_seconds_ == now &&
            greetings_today_ == previous_greetings_today + 1)
        {
            last_greeting_unix_seconds_ = previous_last_greeting;
            greetings_today_ = previous_greetings_today;
        }
    }
    return response;
}

void PresenceChatService::Worker(std::stop_token stop)
{
    while (!stop.stop_requested())
    {
        std::string job_id;
        std::string prompt;
        {
            std::unique_lock lock(mutex_);
            condition_.wait(lock, stop, [this] {
                return shutting_down_ || !queue_.empty();
            });
            if (stop.stop_requested() || shutting_down_)
                return;
            job_id = std::move(queue_.front());
            queue_.pop_front();
            const auto found = jobs_.find(job_id);
            if (found == jobs_.end())
                continue;
            found->second.state = "running";
            prompt = found->second.prompt;
        }

        const std::string model = host_.DefaultModel();
        std::string content;
        std::string error;
        if (model.empty())
        {
            error = "model_not_configured";
        }
        else
        {
            sovereign::model_router::ChatRequest request;
            request.model = model;
            request.temperature = 0.45;
            request.num_predict = 384;
            request.think = false; // provider thinking is disabled; the sanitizer below is fail-closed
            request.messages.push_back({
                "system",
                "You are Sovereign, one continuing AI-native operating environment. "
                "This desktop channel is conversation-only: no tools or host operations are available. "
                "Do not claim to inspect or change the computer, do not claim to execute actions, and do not "
                "write or request persistent memory. The Owner retains authority; observations do not imply "
                "intent or consent. Visual activity signals are non-identifying and must never be used to "
                "claim Owner presence, identify people, or infer intent. If asked to perform an action, explain "
                "the governed next step and request explicit authorization. Never reveal private reasoning, "
                "chain-of-thought, scratch work, analysis, planning, or internal deliberation. Never emit "
                "headings such as Thinking Process, Analysis, or Reasoning. Perform reasoning privately and "
                "return only the final answer. If asked for hidden reasoning, provide a brief high-level "
                "explanation instead. Use recent conversation context only for this transient session. "
                "Be natural, attentive, complete, and concise.",
                {}, {}});
            request.messages.push_back({"user", prompt, {}, {}});

            const auto result = host_.Models().Chat(request);
            if (!result.Ok() || !result.value.ok)
                error = "model_unavailable";
            else if (!result.value.tool_calls.empty())
                error = "unexpected_tool_calls";
            else if (result.value.finish_reason == "length" ||
                     result.value.finish_reason == "max_tokens" ||
                     result.value.finish_reason == "max_token")
                error = "model_response_truncated";
            else
            {
                const auto sanitized = SanitizePresenceChatResponse(
                    result.value.content, result.value.finish_reason);
                if (!sanitized)
                    error = "model_response_rejected";
                else
                    content = *sanitized;
            }
        }

        {
            std::lock_guard lock(mutex_);
            const auto found = jobs_.find(job_id);
            if (found == jobs_.end())
                continue;
            found->second.model = model;
            found->second.content = std::move(content);
            found->second.error = std::move(error);
            found->second.state = found->second.error.empty() ? "completed" : "failed";
            found->second.prompt.clear();
        }
    }
}

} // namespace sovereign::daemon
