#include "desktop_operator.hpp"
#include "sovereign_host.hpp"

#include <cctype>
#include <cstdio>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>
#include <vector>
#ifndef _WIN32
#include <unistd.h>
#endif
#include <string>

namespace {

bool HasHeadedDesktop()
{
    const char* display = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    return (display != nullptr && display[0] != '\0') ||
           (wayland != nullptr && wayland[0] != '\0');
}

bool IsHeadlessExecutionMode()
{
    const char* mode = std::getenv("SOVEREIGN_SYS_HEADLESS");
    return mode != nullptr && std::string(mode) == "1";
}

std::string CanonicalizeActionName(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (char ch : value)
    {
        if (ch == '.' || ch == '-' || ch == ' ' || ch == '/' || ch == ':')
        {
            out.push_back('_');
        }
        else
        {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    while (!out.empty() && out.front() == '_')
    {
        out.erase(out.begin());
    }
    while (!out.empty() && out.back() == '_')
    {
        out.pop_back();
    }
    return out;
}

std::string BuildActionStamp();

class PrivateVoiceDirectory {
public:
    PrivateVoiceDirectory()
    {
        std::error_code ec;
        const auto base = std::filesystem::temp_directory_path(ec);
        if (ec) return;
#ifndef _WIN32
        std::string pattern = (base / "sovereign-voice-XXXXXX").string();
        std::vector<char> writable(pattern.begin(), pattern.end());
        writable.push_back('\0');
        if (char* created = ::mkdtemp(writable.data()); created != nullptr)
            path_ = created;
#else
        for (unsigned attempt = 0; attempt < 16; ++attempt) {
            const auto candidate = base / ("sovereign-voice-" + BuildActionStamp() + "-" + std::to_string(attempt));
            if (std::filesystem::create_directory(candidate, ec)) {
                std::filesystem::permissions(candidate, std::filesystem::perms::owner_all,
                    std::filesystem::perm_options::replace, ec);
                if (!ec) path_ = candidate;
                else std::filesystem::remove_all(candidate, ec);
                return;
            }
            ec.clear();
        }
#endif
    }

    ~PrivateVoiceDirectory()
    {
        if (!path_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }
    }

    explicit operator bool() const noexcept { return !path_.empty(); }
    const std::filesystem::path& Path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

std::string BuildActionStamp()
{
    using clock = std::chrono::system_clock;
    const auto now = clock::now();
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    std::ostringstream oss;
    oss << secs;
    return oss.str();
}

bool WriteDesktopEvidence(
    const sovereign::product::SovereignHost& host,
    const std::string& action,
    const std::string& summary,
    const std::string& mode,
    std::string& report)
{
    const auto evidence_dir = host.DataRoot() / "desktop";
    std::filesystem::create_directories(evidence_dir);
    const auto evidence_path = evidence_dir / ("desktop_action_" + action + "_" + BuildActionStamp() + ".log");

    std::ofstream log(evidence_path, std::ios::out | std::ios::trunc);
    if (!log.is_open())
    {
        report = "desktop action approved but evidence logging failed for action: " + action;
        return false;
    }

    log << "mode=" << mode << '\n';
    log << "action=" << action << '\n';
    log << "summary=" << summary << '\n';
    log << "status=approved" << '\n';
    log.flush();

    report = "desktop action approved; executed in " + mode + " mode; evidence recorded at " + evidence_path.string();
    return true;
}

std::string ExtractExecutionTarget(const std::string& summary)
{
    std::string candidate = summary;
    if (candidate.empty())
    {
        return {};
    }

    const std::array<std::string, 4> delimiters = {" :: ", " | ", " - ", ": "};
    for (const auto& delimiter : delimiters)
    {
        const auto pos = candidate.find(delimiter);
        if (pos == std::string::npos)
        {
            continue;
        }
        const auto first = candidate.substr(0, pos);
        if (!first.empty() && (first.find("://") != std::string::npos || first.find('/') != std::string::npos || first.find('.') != std::string::npos || first.find(' ') == std::string::npos))
        {
            return first;
        }
    }

    if (candidate.find("://") != std::string::npos ||
        candidate.find('/') != std::string::npos ||
        candidate.find('.') != std::string::npos ||
        candidate.find(' ') == std::string::npos)
    {
        return candidate;
    }
    return {};
}

void AppendDesktopAudit(
    sovereign::product::SovereignHost& host,
    const sovereign::PrincipalId& actor,
    const std::string& action,
    const std::string& operation,
    const std::string& detail)
{
    sovereign::audit::AuditEntry entry;
    entry.category = "desktop";
    entry.action = operation;
    entry.actor = actor;
    entry.subject = action;
    entry.detail = detail;
    static_cast<void>(host.Audit().Append(entry));
}

} // namespace

namespace sovereign::product
{

DesktopOperatorGateway::DesktopOperatorGateway(
    SovereignHost& host,
    std::shared_ptr<const platform::ProcessProvider> process_provider)
    : host_(&host),
      process_provider_(process_provider ? std::move(process_provider) :
          platform::CreateNativeProcessProvider())
{
}

std::string DesktopOperatorGateway::ToHex(const std::array<std::uint8_t, 16>& bytes)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(32, '0');
    for (std::size_t i = 0; i < 16; ++i)
    {
        out[i * 2] = kHex[(bytes[i] >> 4) & 0xF];
        out[i * 2 + 1] = kHex[bytes[i] & 0xF];
    }
    return out;
}

bool DesktopOperatorGateway::FromHex(const std::string& hex, std::array<std::uint8_t, 16>& bytes)
{
    if (hex.size() != 32)
    {
        return false;
    }

    auto to_nibble = [](char ch) -> int {
        if (ch >= '0' && ch <= '9')
            return ch - '0';
        if (ch >= 'a' && ch <= 'f')
            return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F')
            return ch - 'A' + 10;
        return -1;
    };

    for (std::size_t i = 0; i < 16; ++i)
    {
        const int hi = to_nibble(hex[i * 2]);
        const int lo = to_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0)
        {
            return false;
        }
        bytes[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}

bool DesktopOperatorGateway::IsAllowedAction(const std::string& action)
{
    const auto normalized = CanonicalizeActionName(action);
    return normalized == "desktop_snapshot" ||
           normalized == "desktop_list_windows" ||
           normalized == "desktop_focus" ||
           normalized == "desktop_input" ||
           normalized == "browser_open" ||
           normalized == "browser_snapshot" ||
           normalized == "browser_act" ||
           normalized == "os_notify" ||
           normalized == "os_files_open" ||
           normalized == "app_open" ||
           normalized == "app_launch";
}

bool DesktopOperatorGateway::RequestAction(
    const PrincipalId& actor,
    const std::string& action,
    const std::string& target,
    const std::string& summary,
    std::string& decision_hex)
{
    if (host_ == nullptr || action.empty())
    {
        return false;
    }

    const auto execution_target = target.empty() ? summary : target;
    const std::string evidence = execution_target.empty() ? summary : execution_target + " :: " + summary;
    const auto request = host_->Governance().RequestDecision(actor, action, evidence, "desktop-operator");
    if (!request.Ok())
    {
        return false;
    }

    AppendDesktopAudit(*host_, actor, action, "request", evidence);
    decision_hex = ToHex(request.value.bytes);
    return true;
}

bool DesktopOperatorGateway::Approve(
    const PrincipalId& actor,
    const std::string& decision_hex,
    const std::string& reason)
{
    if (host_ == nullptr)
    {
        return false;
    }

    governance::DecisionId id{};
    if (!FromHex(decision_hex, id.bytes))
    {
        return false;
    }

    const auto result = host_->Governance().Approve(actor, true, id, reason);
    if (result.Ok())
    {
        AppendDesktopAudit(*host_, actor, host_->Governance().Get(id).value.action, "approve", reason);
    }
    return result.Ok();
}

bool DesktopOperatorGateway::Reject(
    const PrincipalId& actor,
    const std::string& decision_hex,
    const std::string& reason)
{
    if (host_ == nullptr)
    {
        return false;
    }

    governance::DecisionId id{};
    if (!FromHex(decision_hex, id.bytes))
    {
        return false;
    }

    const auto result = host_->Governance().Reject(actor, true, id, reason);
    if (result.Ok())
    {
        AppendDesktopAudit(*host_, actor, host_->Governance().Get(id).value.action, "reject", reason);
    }
    return result.Ok();
}

bool DesktopOperatorGateway::ExecuteApprovedAction(
    const std::string& decision_hex,
    std::string& report)
{
    if (host_ == nullptr)
    {
        return false;
    }

    governance::DecisionId id{};
    if (!FromHex(decision_hex, id.bytes))
    {
        return false;
    }

    const auto decision = host_->Governance().Get(id);
    if (!decision.Ok())
    {
        return false;
    }

    if (decision.value.status != governance::DecisionStatus::Approved)
    {
        AppendDesktopAudit(*host_, decision.value.requester, decision.value.action, "execute_blocked", "decision not approved");
        return false;
    }

    if (!IsAllowedAction(decision.value.action))
    {
        report = "desktop action not allowed by safe operator policy: " + decision.value.action;
        AppendDesktopAudit(*host_, decision.value.requester, decision.value.action, "execute_blocked", report);
        return false;
    }

    const auto normalized_action = CanonicalizeActionName(decision.value.action);
    const bool be_headless = !HasHeadedDesktop() || IsHeadlessExecutionMode();
    if (be_headless)
    {
        const bool ok = WriteDesktopEvidence(
            *host_,
            normalized_action,
            decision.value.summary,
            IsHeadlessExecutionMode() ? "headless-safe" : "safe-headless",
            report);
        AppendDesktopAudit(*host_, decision.value.requester, normalized_action, ok ? "execute" : "execute_failed", report);
        return ok;
    }

    const auto safe_target = ExtractExecutionTarget(decision.value.summary);
    const auto output_path = host_->DataRoot() / "desktop" /
        ("capture_" + BuildActionStamp() + ".png");
    sovereign::platform::ProcessOptions process_options;
    process_options.timeout = std::chrono::seconds(20);
    sovereign::platform::ProcessResult process_result;
    bool dispatched = false;

    if (normalized_action == "desktop_snapshot" || normalized_action == "browser_snapshot")
    {
        std::error_code ec;
        std::filesystem::create_directories(output_path.parent_path(), ec);
        if (!ec) {
            const auto output = output_path.string();
            for (const auto& candidate : std::vector<std::vector<std::string>>{
                    {"gnome-screenshot", "-f", output},
                    {"scrot", "-q", "100", output},
                    {"import", "-window", "root", output}}) {
                process_result = process_provider_->Run(candidate, process_options);
                if (process_result.Ok() && std::filesystem::is_regular_file(output_path, ec)) {
                    dispatched = true;
                    break;
                }
                ec.clear();
            }
        }
    }
    else if (normalized_action == "desktop_list_windows")
    {
        process_options.capture_stdout = true;
        process_options.max_stdout_bytes = 256 * 1024;
        process_result = process_provider_->Run({"wmctrl", "-l"}, process_options);
        dispatched = process_result.Ok();
    }
    else if (normalized_action == "desktop_focus")
    {
        if (safe_target.empty()) {
            report = "desktop focus action missing a valid target";
            return false;
        }
        process_result = process_provider_->Run({"wmctrl", "-a", safe_target}, process_options);
        dispatched = process_result.Ok();
    }
    else if (normalized_action == "browser_open" || normalized_action == "app_open" || normalized_action == "app_launch")
    {
        if (safe_target.empty()) {
            report = "desktop action missing a valid target for execution: " + decision.value.action;
            return false;
        }
        process_result = process_provider_->Run({"xdg-open", safe_target}, process_options);
        dispatched = process_result.Ok();
    }
    else if (normalized_action == "desktop_input")
    {
        if (safe_target.empty()) {
            report = "desktop input action missing a valid target payload: " + decision.value.action;
            return false;
        }
        process_result = process_provider_->Run(
            {"xdotool", "type", "--clearmodifiers", safe_target}, process_options);
        dispatched = process_result.Ok();
    }
    else
    {
        report = "desktop action not supported for execution: " + decision.value.action;
        return false;
    }

    if (!dispatched)
    {
        report = "desktop action execution failed for action: " + decision.value.action;
        if (!process_result.error.empty()) report += " (" + process_result.error + ")";
        else report += " (process exit=" + std::to_string(process_result.exit_code) + ")";
        AppendDesktopAudit(*host_, decision.value.requester, decision.value.action, "execute_failed", report);
        return false;
    }

    const bool ok = WriteDesktopEvidence(
        *host_,
        decision.value.action,
        decision.value.summary,
        "headed-execution",
        report);
    AppendDesktopAudit(*host_, decision.value.requester, decision.value.action, ok ? "execute" : "execute_failed", report);
    return ok;
}

DesktopOperatorStatus DesktopOperatorGateway::Status(std::size_t audit_limit) const
{
    DesktopOperatorStatus out;
    out.has_display = HasHeadedDesktop();
    if (IsHeadlessExecutionMode() || !out.has_display)
    {
        out.mode = "headless";
    }
    else
    {
        out.mode = "headed";
    }

    if (host_ == nullptr)
    {
        return out;
    }

    const auto cu = host_->Capabilities().IsEnabled("host.computer_use");
    out.computer_use_enabled = cu.Ok() && cu.value;
    out.active_purpose_id = host_->Purpose().CurrentPurposeId();

    const auto pending = host_->Governance().ListPending();
    if (pending.Ok())
    {
        out.pending_decisions = pending.value.size();
    }

    std::error_code ec;
    const auto evidence_dir = host_->DataRoot() / "desktop";
    if (std::filesystem::exists(evidence_dir, ec) && std::filesystem::is_directory(evidence_dir, ec))
    {
        for (const auto& entry : std::filesystem::directory_iterator(evidence_dir, ec))
        {
            if (entry.is_regular_file(ec))
            {
                ++out.evidence_files;
            }
        }
    }

    const auto desktop_audits = host_->Audit().ListByCategory("desktop", audit_limit);
    if (desktop_audits.Ok())
    {
        for (const auto& item : desktop_audits.value)
        {
            out.recent_audit_events.push_back(
                "desktop:" + item.action + " subject=" + item.subject + " detail=" + item.detail);
        }
    }

    const auto gov_audits = host_->Audit().ListByCategory("governance", audit_limit);
    if (gov_audits.Ok())
    {
        for (const auto& item : gov_audits.value)
        {
            if (out.recent_audit_events.size() >= audit_limit)
            {
                break;
            }
            if (item.action.rfind("purpose.", 0) == 0)
            {
                out.recent_audit_events.push_back(
                    "governance:" + item.action + " subject=" + item.subject + " detail=" + item.detail);
            }
        }
    }

    return out;
}
DesktopDriveReceipt DesktopOperatorGateway::DriveWindow(
    const std::string& op,
    const std::string& target_app,
    const std::string& payload,
    bool require_headed)
{
    DesktopDriveReceipt out;
    out.op = op;
    out.target_app = target_app;
    if (host_ == nullptr) { out.reason = "host_not_bound"; return out; }
    const auto st = Status(0);
    out.headed = st.has_display;
    const bool valid_op = (op == "focus_window" || op == "click_element" || op == "type_text" || op == "read_tree");
    if (!valid_op) { out.reason = "unsupported_drive_op:" + op; return out; }
    if (require_headed && !st.has_display) { out.reason = "headed_display_required"; return out; }
    const auto gate = host_->Gate().RequireForAction("desktop");
    if (!gate.allowed) { out.reason = gate.reason.empty() ? "capability_denied:host.sys" : gate.reason; return out; }
    if (!host_->Policy().IsInventoryAppAllowed(target_app)) { out.reason = "app_not_in_unified_inventory:" + target_app; return out; }
    out.allowed = true;
    out.executed = false;
    bool live_dispatched = false;
    const char* drv_dry = std::getenv("SOVEREIGN_DRIVE_DRY_RUN");
    const bool dry_drv = (drv_dry != nullptr && std::string(drv_dry) == "1");
    if (dry_drv)
    {
        out.reason = "dry_run_not_executed";
    }
    else if (!out.headed)
    {
        out.reason = "headless_not_executed";
    }
    else if (op != "focus_window" && op != "read_tree")
    {
        out.reason = "live_operation_not_supported";
    }
    else
    {
        auto safe = [](const std::string& value) {
            std::string filtered;
            for (char c : value)
                if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ' ')
                    filtered.push_back(c);
            return filtered;
        };
        const std::string target_safe = safe(payload.empty() ? target_app : payload);
        sovereign::platform::ProcessOptions options;
        options.timeout = std::chrono::seconds(5);
        if (op == "focus_window" && !target_safe.empty())
            live_dispatched = process_provider_->Run({"wmctrl", "-a", target_safe}, options).Ok();
        else if (op == "read_tree")
            live_dispatched = process_provider_->Run({"wmctrl", "-l"}, options).Ok();
        out.executed = live_dispatched;
        out.reason = live_dispatched ? "driven_live_wmctrl" : "live_dispatch_failed";
    }
    const std::string obs = op + ":" + target_app + ":" + payload;
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : obs) { h ^= c; h *= 1099511628211ULL; }
    std::string hex(16, '0');
    std::snprintf(hex.data(), hex.size() + 1, "%016llx", static_cast<unsigned long long>(h));
    out.evidence_hash = hex;
    sovereign::audit::AuditEntry ae;
    ae.category = "desktop_drive";
    ae.action = "window." + op;
    ae.subject = target_app;
    ae.detail = "hash=" + out.evidence_hash + " headed=" + std::string(out.headed ? "1" : "0") +
        " executed=" + std::string(out.executed ? "1" : "0") + " reason=" + out.reason;
    (void)host_->Audit().Append(ae);
    sovereign::memory::MemoryRecord mr;
    mr.tags = {"desktop_drive", op, target_app};
    mr.body = "op=" + op + " app=" + target_app + " hash=" + out.evidence_hash +
        " executed=" + std::string(out.executed ? "1" : "0") + " reason=" + out.reason;
    (void)host_->Memory().Append(mr);
    return out;
}

VoiceRouteReceipt DesktopOperatorGateway::RouteVoice(
    const std::string& mode,
    const std::string& utterance)
{
    VoiceRouteReceipt out;
    out.mode = mode;
    out.utterance = utterance;
    if (host_ == nullptr) { out.reason = "host_not_bound"; return out; }
    if (mode != "speak" && mode != "listen" && mode != "intent")
    {
        out.reason = "unsupported_voice_mode:" + mode;
        return out;
    }
    if (utterance.empty()) { out.reason = "empty_utterance"; return out; }
    const auto gate = host_->Gate().RequireForAction("voice");
    if (!gate.allowed)
    {
        out.reason = gate.reason.empty() ? "capability_denied:host.voice" : gate.reason;
        return out;
    }
    if (mode == "intent")
    {
        const bool dangerous = (utterance.find("delete") != std::string::npos ||
                                utterance.find("wipe") != std::string::npos ||
                                utterance.find("shutdown") != std::string::npos ||
                                utterance.find("sudo") != std::string::npos);
        if (dangerous)
        {
            out.reason = "governance_approval_required_for_mutating_voice_intent";
            sovereign::audit::AuditEntry ae;
            ae.category = "voice";
            ae.action = "voice.intent.blocked";
            ae.subject = mode;
            ae.detail = out.reason;
            (void)host_->Audit().Append(ae);
            return out;
        }
    }
    out.allowed = true;
    out.routed = true;
    bool audio_dispatched = false;
    const char* voc_dry = std::getenv("SOVEREIGN_VOICE_DRY_RUN");
    const bool dry_voc = (voc_dry != nullptr && std::string(voc_dry) == "1");
    if (!dry_voc && mode == "speak")
    {
        const char* home = std::getenv("HOME");
        const char* env_m = std::getenv("SOVEREIGN_PIPER_MODEL");
        std::string piper_bin = home ? (std::string(home) + "/.local/bin/piper") : "";
        if (piper_bin.empty() || !std::filesystem::exists(piper_bin))
            piper_bin = "piper"; // resolved by execvp through the inherited PATH
        std::string model_path = env_m ? std::string(env_m) : (home ? (std::string(home) + "/.local/share/piper/en_US-lessac-medium.onnx") : "");
        if (model_path.empty() || !std::filesystem::exists(model_path))
            if (std::filesystem::exists("/etc/sovereign/voices/en_US-lessac-medium.onnx")) model_path = "/etc/sovereign/voices/en_US-lessac-medium.onnx";
        if (!model_path.empty() && std::filesystem::exists(model_path))
        {
            std::string clean;
            for (char c : utterance) if (std::isalnum(static_cast<unsigned char>(c)) || c==' ' || c=='.' || c==',' || c=='-' || c=='!') clean.push_back(c);
            if (!clean.empty())
            {
                PrivateVoiceDirectory temporary;
                if (temporary) {
                    const auto audio_path = (temporary.Path() / "speech.wav").string();
                    sovereign::platform::ProcessOptions synth_options;
                    synth_options.timeout = std::chrono::seconds(90);
                    synth_options.stdin_data = clean + "\n";
                    const auto synthesized = process_provider_->Run(
                        {piper_bin, "--model", model_path, "--output_file", audio_path}, synth_options);
                    if (synthesized.Ok()) {
                        sovereign::platform::ProcessOptions playback_options;
                        playback_options.timeout = std::chrono::seconds(60);
                        auto playback = process_provider_->Run({"pw-play", audio_path}, playback_options);
                        if (!playback.Ok())
                            playback = process_provider_->Run({"aplay", audio_path}, playback_options);
                        audio_dispatched = playback.Ok();
                    }
                }
            }
        }
    }
    out.reason = audio_dispatched ? "routed_and_spoken_piper" : "routed_on_same_router";
    const std::string raw = mode + ":" + utterance;
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : raw) { h ^= c; h *= 1099511628211ULL; }
    std::string hex(16, '0');
    std::snprintf(hex.data(), hex.size() + 1, "%016llx", static_cast<unsigned long long>(h));
    out.evidence_hash = hex;
    sovereign::audit::AuditEntry ae;
    ae.category = "voice";
    ae.action = "voice." + mode;
    ae.subject = mode;
    // Raw speech is transient. Preserve only non-reversible evidence in audit;
    // long-term memory requires the separate end-of-session consent/review path.
    ae.detail = "hash=" + out.evidence_hash + " utterance_bytes=" +
        std::to_string(utterance.size()) + " mode=" + mode;
    (void)host_->Audit().Append(ae);
    return out;
}

} // namespace sovereign::product
