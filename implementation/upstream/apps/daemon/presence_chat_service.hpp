#pragma once

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>

#include "../../core/presence/presence_greeting_policy.hpp"
#include "../../core/presence/owner_face_presence_policy.hpp"

namespace sovereign::product { class SovereignHost; }

namespace sovereign::daemon
{

// Removes provider-side private reasoning and rejects incomplete/truncated output.
[[nodiscard]] std::optional<std::string> SanitizePresenceChatResponse(
    std::string content, std::string_view finish_reason = {});

// Bounded, in-memory-only conversation jobs. This service never writes memory,
// invokes tools, or opens another SovereignHost/data root.
class PresenceChatService
{
public:
    explicit PresenceChatService(
        sovereign::product::SovereignHost& host,
        sovereign::presence::PresenceGreetingConfig greeting_config = {});
    ~PresenceChatService();

    PresenceChatService(const PresenceChatService&) = delete;
    PresenceChatService& operator=(const PresenceChatService&) = delete;

    [[nodiscard]] std::string Submit(const std::string& prompt);
    [[nodiscard]] std::string Poll(const std::string& job_id);
    [[nodiscard]] std::string CheckVisualPresenceCapability();
    [[nodiscard]] std::string BindOwnerFacePresenceSession(std::string session_id_hex);
    [[nodiscard]] std::string CheckOwnerFacePresence();
    [[nodiscard]] std::string SetVisualPresenceEnabled(
        bool enabled, bool portal_permission_confirmed);
    [[nodiscard]] std::string SubmitVisualActivityGreeting(bool activity_detected);

private:
    struct Job
    {
        std::string id;
        std::string prompt;
        std::string state{"queued"};
        std::string model;
        std::string content;
        std::string error;
        std::size_t prompt_bytes{0};
        std::chrono::steady_clock::time_point created_at{};
    };

    [[nodiscard]] std::string SubmitInternal(
        const std::string& prompt, bool owner_initiated, bool require_idle = false);
    void Worker(std::stop_token stop);
    static std::string JsonEscape(const std::string& value);
    static std::string Error(const std::string& code);
    struct OwnerPresenceStatus
    {
        bool active{false};
        std::uint64_t expires_at_unix_seconds{0};
        std::string reason;
    };
    [[nodiscard]] OwnerPresenceStatus ValidateOwnerFacePresenceLocked();
    void ClearOwnerFacePresenceLocked(const std::string& reason);

    sovereign::product::SovereignHost& host_;
    sovereign::presence::PresenceGreetingConfig greeting_config_;
    bool visual_presence_opted_in_{false};
    bool portal_permission_confirmed_{false};
    std::array<std::uint8_t, 16> owner_face_presence_session_id_{};
    bool owner_face_presence_session_bound_{false};
    std::uint64_t owner_face_presence_expires_at_unix_seconds_{0};
    std::uint64_t last_user_activity_unix_seconds_{0};
    std::uint64_t last_greeting_unix_seconds_{0};
    std::uint32_t greetings_today_{0};
    std::uint32_t local_day_key_{0};
    std::mutex visual_presence_mutex_;
    std::mutex mutex_;
    std::condition_variable_any condition_;
    std::deque<std::string> queue_;
    std::unordered_map<std::string, Job> jobs_;
    std::uint64_t next_id_{1};
    bool shutting_down_{false};
    std::jthread worker_;
};

} // namespace sovereign::daemon
