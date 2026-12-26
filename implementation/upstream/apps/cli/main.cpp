#include "workspace_blueprints.hpp"
#include "capability_gate.hpp"
#include "node_registry.hpp"
#include "capability_registry.hpp"
#include "memory_facets.hpp"
#include "secret_manager.hpp"
#include "personal_context.hpp"
#include "health.hpp"
#include "../../core/federation/vtb.hpp"
// Sovereign local CLI — in-process SovereignHost surface (not a network gateway).

#include "sovereign_host.hpp"
#include "service_orchestrator.hpp"
#include "transparency_report.hpp"
#include "domain_tool_runner.hpp"
#include "identity_verifier.hpp"
#include "free_form.hpp"
#include "adversarial.hpp"
#include "initiative.hpp"
#include "decision_engine.hpp"
#include "archive_service.hpp"
#include "http_client.hpp"
#include "process_provider.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <map>
#include <openssl/crypto.h>
#include <termios.h>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{

struct RecoveryPassphrase
{
    std::string value;
    ~RecoveryPassphrase()
    {
        if (!value.empty())
        {
            OPENSSL_cleanse(value.data(), value.size());
        }
    }
    bool empty() const { return value.empty(); }
};

RecoveryPassphrase ReadHiddenInput(const std::string& prompt)
{
    RecoveryPassphrase result;
    if (!::isatty(STDIN_FILENO))
        return result;
    termios original{};
    if (::tcgetattr(STDIN_FILENO, &original) != 0)
        return result;
    termios hidden = original;
    hidden.c_lflag &= static_cast<tcflag_t>(~ECHO);
    std::cerr << prompt << std::flush;
    if (::tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) != 0)
    {
        std::cerr << "\n";
        return result;
    }
    const bool read_ok = static_cast<bool>(std::getline(std::cin, result.value));
    (void)::tcsetattr(STDIN_FILENO, TCSAFLUSH, &original);
    std::cerr << "\n";
    if (!read_ok)
        result.value.clear();
    return result;
}

RecoveryPassphrase ReadRecoveryPassphrase()
{
    RecoveryPassphrase result;
    const char* environment_value = std::getenv("SOVEREIGN_RECOVERY_PASSPHRASE");
    if (environment_value != nullptr && environment_value[0] != '\0')
    {
        result.value = environment_value;
        return result;
    }
    return ReadHiddenInput("Recovery passphrase: ");
}

sovereign::platform::ProcessResult RunHostProcess(
    const std::vector<std::string>& arguments,
    const sovereign::platform::ProcessOptions& options = {})
{
    static const auto provider = sovereign::platform::CreateNativeProcessProvider();
    return provider->Run(arguments, options);
}

int RunProgram(const std::vector<std::string>& arguments)
{
    sovereign::platform::ProcessOptions options;
    options.timeout = std::chrono::minutes(30);
    options.inherit_output = true;
    options.inherit_stdin = true;
    const auto result = RunHostProcess(arguments, options);
    return result.started ? result.exit_code : 127;
}

bool IsSafeSshTarget(const std::string& target)
{
    if (target.empty() || target.front() == '-')
    {
        return false;
    }
    return std::all_of(target.begin(), target.end(), [](unsigned char ch) {
        return std::isalnum(ch) || ch == '@' || ch == '.' || ch == '_' ||
               ch == '-' || ch == ':' || ch == '[' || ch == ']';
    });
}

int RunBashScript(
    const std::string& script,
    const std::vector<std::string>& arguments,
    const std::string& environment_name = {},
    const std::string& environment_value = {},
    bool quiet = false)
{
    std::vector<std::string> argv;
    argv.reserve(arguments.size() + 2);
    argv.emplace_back("bash");
    argv.push_back(script);
    argv.insert(argv.end(), arguments.begin(), arguments.end());

    sovereign::platform::ProcessOptions options;
    options.timeout = std::chrono::minutes(30);
    options.inherit_output = !quiet;
    options.inherit_stdin = true;
    if (!environment_name.empty())
        options.environment.emplace_back(environment_name, environment_value);
    const auto result = RunHostProcess(argv, options);
    return result.started ? result.exit_code : 127;
}

sovereign::platform::ProcessResult RunBashScriptCaptured(
    const std::string& script,
    const std::vector<std::string>& arguments,
    const std::string& environment_name = {},
    const std::string& environment_value = {})
{
    std::vector<std::string> argv;
    argv.reserve(arguments.size() + 2);
    argv.emplace_back("bash");
    argv.push_back(script);
    argv.insert(argv.end(), arguments.begin(), arguments.end());

    sovereign::platform::ProcessOptions options;
    options.timeout = std::chrono::minutes(30);
    options.capture_stdout = true;
    options.max_stdout_bytes = 1024 * 1024;
    options.inherit_output = false;
    options.inherit_stdin = true;
    if (!environment_name.empty())
        options.environment.emplace_back(environment_name, environment_value);
    return RunHostProcess(argv, options);
}

std::filesystem::path DefaultDataRoot()
{
    if (const char* root = std::getenv("SOVEREIGN_DATA_ROOT");
        root != nullptr && root[0] != '\0')
    {
        return std::filesystem::path(root);
    }
    const char* home = std::getenv("HOME");
    if (home != nullptr && home[0] != '\0')
    {
        return std::filesystem::path(home) / ".local" / "share" / "sovereign";
    }
    return std::filesystem::temp_directory_path() / "sovereign";
}

std::string JsonEscape(const std::string& input);
bool LoadSession(const std::filesystem::path& data_root,
                 std::array<std::uint8_t, 16>& session_id);

namespace {

bool LoadActiveSession(
    sovereign::product::SovereignHost& host,
    sovereign::identity::Session& out,
    bool owner_only,
    std::string& error)
{
    std::array<std::uint8_t, 16> session_bytes{};
    const char* session_override = std::getenv("SOVEREIGN_ACTIVE_SESSION_ID");
    if (session_override != nullptr && session_override[0] != '\0')
    {
        if (!sovereign::FromHex(session_override, session_bytes))
        {
            error = "active_session_id_invalid";
            return false;
        }
    }
    else if (!LoadSession(DefaultDataRoot(), session_bytes))
    {
        error = "no_session_login_required";
        return false;
    }
    sovereign::identity::SessionId session_id{};
    session_id.bytes = session_bytes;
    const auto session = host.Identity().ValidateSession(session_id);
    if (!session.Ok())
    {
        error = "active_session_invalid";
        return false;
    }
    if (owner_only)
    {
        const auto principal = host.Identity().GetPrincipal(session.value.principal_id);
        if (!principal.Ok() ||
            principal.value.kind != sovereign::identity::PrincipalKind::Owner ||
            principal.value.status != sovereign::identity::PrincipalStatus::Active)
        {
            error = "active_owner_session_required";
            return false;
        }
        const auto roles = host.Identity().GetRoles(session.value.principal_id);
        if (!roles.Ok() ||
            std::find(roles.value.begin(), roles.value.end(), "owner") == roles.value.end())
        {
            error = "active_owner_role_required";
            return false;
        }
    }
    out = session.value;
    return true;
}

std::string RequestOwnerDecision(
    sovereign::product::SovereignHost& host,
    const std::string& action,
    const std::string& summary,
    std::string& error)
{
    sovereign::identity::Session session{};
    if (!LoadActiveSession(host, session, false, error))
        return {};
    const auto recommendation =
        host.Cognitive().RecommendAction(session.principal_id, action, summary, "cli");
    if (!recommendation.Ok())
    {
        error = "approval_request_failed";
        return {};
    }
    return sovereign::ToHex(recommendation.value.governance_decision_id);
}

bool VerifyOwnerDecision(
    sovereign::product::SovereignHost& host,
    const std::string& decision_hex,
    const std::string& expected_action,
    const std::string& expected_summary,
    std::string& error,
    sovereign::PrincipalId* verified_owner = nullptr)
{
    sovereign::identity::Session owner_session{};
    if (!LoadActiveSession(host, owner_session, true, error))
        return false;
    sovereign::governance::DecisionId id{};
    if (!sovereign::FromHex(decision_hex, id.bytes))
    {
        error = "invalid_decision_id";
        return false;
    }
    const auto decision = host.Governance().Get(id);
    if (!decision.Ok())
    {
        error = "decision_not_found";
        return false;
    }
    if (decision.value.status != sovereign::governance::DecisionStatus::Approved)
    {
        error = "decision_not_approved";
        return false;
    }
    if (decision.value.action != expected_action ||
        decision.value.summary != expected_summary)
    {
        error = "decision_scope_mismatch";
        return false;
    }
    if (decision.value.resolved_by.bytes != owner_session.principal_id.bytes ||
        decision.value.resolution_reason.empty())
    {
        error = "decision_not_owner_approved_by_active_owner";
        return false;
    }
    if (verified_owner != nullptr)
        *verified_owner = owner_session.principal_id;
    return true;
}

// Returns optional exit code if handled; -1 if not this family of commands.
int TryCapabilityAndNodeCommands(sovereign::product::SovereignHost& host, int argc, char** argv, const std::string& cmd)
{

    if (cmd == "vtb-request" || cmd == "vtb-approve" ||
        cmd == "vtb-shadow" || cmd == "vtb-enroll" ||
        cmd == "vtb-revoke" || cmd == "vtb-list" ||
        cmd == "vtb-status")
    {
        using sovereign::federation::VtbEnrollment;
        using sovereign::federation::VtbEngine;
        using sovereign::federation::VtbState;

        auto usage = [&]() {
            std::cerr << "usage: sovereign-cli vtb-request <node-id> [tools] [egress]\n"
                      << "       sovereign-cli vtb-approve <node-id>\n"
                      << "       sovereign-cli vtb-shadow <node-id>\n"
                      << "       sovereign-cli vtb-enroll <node-id>\n"
                      << "       sovereign-cli vtb-revoke <node-id>\n"
                      << "       sovereign-cli vtb-list\n"
                      << "       sovereign-cli vtb-status [node-id]\n"
                      << "tools and egress are comma-separated; egress is not permitted.\n";
        };
        auto parse_tokens = [](const std::string& value,
                               std::vector<std::string>& tokens) {
            if (value.empty() || value == "-" || value == "none")
                return true;
            std::size_t start = 0;
            while (start <= value.size()) {
                const auto comma = value.find(',', start);
                const auto end = comma == std::string::npos ? value.size() : comma;
                if (end == start)
                    return false;
                tokens.push_back(value.substr(start, end - start));
                if (comma == std::string::npos)
                    break;
                start = comma + 1;
            }
            return true;
        };
        auto print_enrollment = [](const VtbEnrollment& enrollment) {
            std::cout << "node_id=" << enrollment.node_id
                      << " state=" << sovereign::federation::VtbStateName(enrollment.state)
                      << " owner_approved=" << (enrollment.owner_approved ? 1 : 0)
                      << " tier=owner_gate network_authority=0 node_compute=1 tools=";
            for (std::size_t i = 0; i < enrollment.tools.size(); ++i) {
                if (i != 0)
                    std::cout << ',';
                std::cout << enrollment.tools[i];
            }
            std::cout << " egress=none\n";
        };
        auto audit_denial = [&](const std::string& node_id,
                                sovereign::federation::VtbError error) {
            sovereign::audit::AuditEntry entry;
            entry.category = "identity";
            entry.action = cmd + "_denied";
            entry.subject = node_id;
            entry.detail = std::string("tier=owner_gate result=") +
                           sovereign::federation::VtbErrorToString(error);
            (void)host.Audit().Append(entry);
        };

        if ((cmd == "vtb-request" && (argc < 3 || argc > 5)) ||
            ((cmd == "vtb-approve" || cmd == "vtb-shadow" ||
              cmd == "vtb-enroll" || cmd == "vtb-revoke") && argc != 3) ||
            (cmd == "vtb-list" && argc != 2) ||
            (cmd == "vtb-status" && argc > 3)) {
            usage();
            return 2;
        }

        VtbEngine vtb;
        if (!vtb.Open(host.DataRoot())) {
            std::cerr << "vtb storage unavailable\n";
            return 1;
        }

        if (cmd == "vtb-list" || cmd == "vtb-status") {
            if (cmd == "vtb-status" && argc == 3) {
                auto result = vtb.List();
                for (const auto& enrollment : result) {
                    if (enrollment.node_id == argv[2]) {
                        print_enrollment(enrollment);
                        return 0;
                    }
                }
                std::cerr << "vtb node not found\n";
                return 1;
            }

            const auto enrollments = vtb.List();
            if (cmd == "vtb-list") {
                for (const auto& enrollment : enrollments)
                    print_enrollment(enrollment);
                std::cout << "vtb_count=" << enrollments.size() << "\n";
                return 0;
            }

            std::size_t pending = 0;
            std::size_t quarantined = 0;
            std::size_t shadow = 0;
            std::size_t enrolled = 0;
            std::size_t revoked = 0;
            for (const auto& enrollment : enrollments) {
                switch (enrollment.state) {
                    case VtbState::PendingOwner: ++pending; break;
                    case VtbState::Quarantined: ++quarantined; break;
                    case VtbState::Shadow: ++shadow; break;
                    case VtbState::Enrolled: ++enrolled; break;
                    case VtbState::Revoked: ++revoked; break;
                }
            }
            std::cout << "tier=owner_gate vtb_count=" << enrollments.size()
                      << " pending_owner=" << pending
                      << " quarantined=" << quarantined
                      << " shadow=" << shadow << " enrolled=" << enrolled
                      << " revoked=" << revoked
                      << " network_authority=0 biometric=none\n";
            return 0;
        }

        const std::string node_id = argv[2];
        if (cmd == "vtb-request") {
            std::vector<std::string> tools;
            std::vector<std::string> egress;
            if ((argc >= 4 && !parse_tokens(argv[3], tools)) ||
                (argc >= 5 && !parse_tokens(argv[4], egress))) {
                std::cerr << "tools and egress must be comma-separated tokens\n";
                return 2;
            }
            const auto result = vtb.RequestEnrollment(node_id, tools, egress);
            if (!result.Ok()) {
                audit_denial(node_id, result.error);
                std::cerr << "vtb request failed: "
                          << sovereign::federation::VtbErrorToString(result.error) << "\n";
                return 1;
            }
            print_enrollment(result.value);
            return 0;
        }
        if (cmd == "vtb-approve") {
            const auto result = vtb.ApproveOwner(node_id);
            if (!result.Ok()) {
                audit_denial(node_id, result.error);
                std::cerr << "vtb approval failed: "
                          << sovereign::federation::VtbErrorToString(result.error) << "\n";
                return 1;
            }
            print_enrollment(result.value);
            return 0;
        }
        if (cmd == "vtb-shadow") {
            const auto result = vtb.SetShadow(node_id);
            if (!result.Ok()) {
                audit_denial(node_id, result.error);
                std::cerr << "vtb shadow failed: "
                          << sovereign::federation::VtbErrorToString(result.error) << "\n";
                return 1;
            }
            print_enrollment(result.value);
            return 0;
        }
        if (cmd == "vtb-revoke") {
            const auto result = vtb.Revoke(node_id);
            if (!result.Ok()) {
                audit_denial(node_id, result.error);
                std::cerr << "vtb revoke failed: "
                          << sovereign::federation::VtbErrorToString(result.error) << "\n";
                return 1;
            }
            print_enrollment(result.value);
            return 0;
        }

        const auto enrollment = vtb.List();
        const auto approved = std::find_if(
            enrollment.begin(), enrollment.end(),
            [&](const VtbEnrollment& item) { return item.node_id == node_id; });
        if (approved == enrollment.end()) {
            audit_denial(node_id, sovereign::federation::VtbError::NotFound);
            std::cerr << "vtb node not found\n";
            return 1;
        }
        if (!approved->owner_approved || approved->state == VtbState::Revoked) {
            audit_denial(node_id, sovereign::federation::VtbError::InvalidState);
            std::cerr << "vtb enrollment requires explicit vtb-approve\n";
            return 1;
        }
        auto* peer_auth = vtb.PeerAuthentication();
        if (peer_auth == nullptr) {
            std::cerr << "vtb peer authentication unavailable\n";
            return 1;
        }
        const auto peer = peer_auth->Enroll(node_id, host.Nodes());
        if (!peer.Ok()) {
            sovereign::audit::AuditEntry entry;
            entry.category = "identity";
            entry.action = "vtb_peer_enroll_denied";
            entry.subject = node_id;
            entry.detail = "tier=owner_gate result=" +
                           std::string(sovereign::federation::PeerAuthErrorToString(peer.error));
            (void)host.Audit().Append(entry);
            std::cerr << "vtb peer enrollment failed: "
                      << sovereign::federation::PeerAuthErrorToString(peer.error) << "\n";
            return 1;
        }
        sovereign::audit::AuditEntry entry;
        entry.category = "identity";
        entry.action = "vtb_peer_enrolled";
        entry.subject = node_id;
        entry.detail = "tier=owner_gate state=enrolled secret=redacted";
        if (!host.Audit().Append(entry).Ok()) {
            (void)peer_auth->Revoke(node_id);
            std::cerr << "vtb enrollment audit failed; peer credential revoked\n";
            return 1;
        }
        std::cout << "node_id=" << node_id << " state="
                  << sovereign::federation::VtbStateName(approved->state)
                  << " peer_secret=" << peer.value << " one_time=1\n";
        return 0;
    }

    if (cmd == "capability-gate-check") {
        if (argc < 3) { std::cerr << "usage: capability-gate-check <action-or-id>\n"; return 2; }
        sovereign::capability::CapabilityRegistry caps;
        if (caps.Open(host.DataRoot()) != sovereign::capability::CapabilityError::Ok) {
            std::cerr << "capability open failed\n"; return 1;
        }
        (void)caps.SeedDefaults();
        sovereign::capability::CapabilityGate gate(caps);
        std::string key = argv[2];
        auto d = (key.find('.') != std::string::npos && key.rfind("host.", 0) == 0)
            ? gate.Require(key)
            : gate.RequireForAction(key);
        // also allow raw id without host. prefix
        if (!d.allowed && key.find('.') != std::string::npos)
            d = gate.Require(key);
        std::cout << "capability_id=" << d.capability_id
                  << " allowed=" << (d.allowed ? 1 : 0)
                  << " lock_state=" << (d.lock_state == sovereign::capability::CapabilityLockState::Locked ? "locked" : "unlocked")
                  << " reason=" << d.reason << "\n";
        return d.allowed ? 0 : 3;
    }

    if (cmd == "capability-seed" || cmd == "capability-list" || cmd == "capability-enable"
        || cmd == "capability-disable" || cmd == "capability-check"
        || cmd == "capability-lock" || cmd == "capability-unlock")
    {
        // SovereignHost owns the live capability registry. Opening a second
        // registry over the same file can be overwritten by host teardown.
        auto& caps = host.Capabilities();
        if (cmd == "capability-seed") {
            auto r = caps.SeedDefaults();
            if (!r.Ok()) { std::cerr << "seed failed\n"; return 1; }
            std::cout << "seeded_added=" << r.value << "\n"; return 0;
        }
        if (cmd == "capability-list") {
            auto r = caps.List();
            if (!r.Ok()) { std::cerr << "list failed\n"; return 1; }
            if (r.value.empty()) { (void)caps.SeedDefaults(); r = caps.List(); }
            for (const auto& c : r.value)
                std::cout << "id=" << c.id << " enabled=" << (c.enabled ? 1 : 0)
                          << " lock_state=" << (c.lock_state == sovereign::capability::CapabilityLockState::Locked ? "locked" : "unlocked")
                          << " source=" << c.source << " desc=" << c.description << "\n";
            return 0;
        }
        if (argc < 3) { std::cerr << "usage: " << cmd << " <id> [--decision-id HEX]\n"; return 2; }
        const std::string id = argv[2];
        std::string decision_hex;
        for (int i = 3; i < argc; ++i) {
            if (std::string(argv[i]) == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else {
                std::cerr << "unknown capability command option\n";
                return 2;
            }
        }
        if (cmd == "capability-enable" || cmd == "capability-disable") {
            sovereign::identity::Session actor_session{};
            std::string session_error;
            if (!LoadActiveSession(host, actor_session, false, session_error)) {
                std::cerr << "capability_mutation_denied reason=" << session_error << "\n";
                return 3;
            }
        }
        if (cmd == "capability-enable" || cmd == "capability-unlock") {
            const std::string action = cmd == "capability-enable"
                ? "capability.enable" : "capability.unlock";
            if (decision_hex.empty()) {
                std::string error;
                const auto pending = RequestOwnerDecision(host, action, id, error);
                std::cout << "status=pending_approval action=" << action
                          << " capability=" << id << " decision_hex=" << pending << "\n";
                return pending.empty() ? 1 : 0;
            }
            std::string approval_error;
            if (!VerifyOwnerDecision(host, decision_hex, action, id, approval_error)) {
                std::cerr << "governance_denied reason=" << approval_error << "\n";
                return 3;
            }
        }
        if (cmd == "capability-enable" || cmd == "capability-disable") {
            auto r = caps.SetEnabled(id, cmd == "capability-enable");
            if (!r.Ok()) { std::cerr << "set failed\n"; return 1; }
            std::cout << "id=" << id << " enabled=" << (cmd == "capability-enable" ? 1 : 0) << "\n";
            return 0;
        }
        if (cmd == "capability-lock" || cmd == "capability-unlock") {
            const auto state = cmd == "capability-lock"
                ? sovereign::capability::CapabilityLockState::Locked
                : sovereign::capability::CapabilityLockState::Unlocked;
            auto r = caps.SetLockState(id, state);
            if (!r.Ok()) { std::cerr << "set failed\n"; return 1; }
            std::cout << "id=" << id << " lock_state=" << (state == sovereign::capability::CapabilityLockState::Locked ? "locked" : "unlocked") << "\n";
            return 0;
        }
        auto r = caps.IsEnabled(id);
        if (!r.Ok()) { std::cerr << "check failed\n"; return 1; }
        auto lock_state = caps.GetLockState(id);
        if (!lock_state.Ok()) { std::cerr << "check failed\n"; return 1; }
        std::cout << "id=" << id << " enabled=" << (r.value ? 1 : 0)
                  << " lock_state=" << (lock_state.value == sovereign::capability::CapabilityLockState::Locked ? "locked" : "unlocked") << "\n";
        return 0;
    }
    if (cmd.rfind("node-", 0) != 0 || cmd == "node-execute" || cmd == "node-replace") return -1;
    // The host already owns the open registry. Never open a second snapshot
    // over nodes.dat: host teardown persists the authoritative in-memory state.
    auto& nodes = host.Nodes();
    if (cmd == "node-local-ensure-sixteen") {
        std::string decision_hex;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else {
                std::cerr << "usage: node-local-ensure-sixteen [--decision-id HEX]\n";
                return 2;
            }
        }
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            return 3;
        }
        const std::string summary = "metadata-only:16-workspaces";
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.local_ensure_sixteen", summary, error);
            std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.local_ensure_sixteen", summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            return 3;
        }
        auto result = nodes.EnsureSixteenLocalNodes();
        if (!result.Ok()) {
            std::cerr << "ensure local nodes failed\n";
            return 1;
        }
        sovereign::audit::AuditEntry ae;
        ae.category = "federation"; ae.action = "node.local_ensure_sixteen";
        ae.subject = "all-workspaces";
        ae.detail = summary + " decision=" + decision_hex + " runtime_instances=0";
        (void)host.Audit().Append(ae);
        std::cout << "metadata_records=" << result.value
                  << " runtime_instances=0\n";
        return result.value == 16 ? 0 : 1;
    }
    if (cmd == "node-conformance" || cmd == "node-conformance-list") {
        if (cmd == "node-conformance-list") {
            if (argc != 2) {
                std::cerr << "usage: node-conformance-list\n";
                return 2;
            }
            std::cout << "nixos-host\nnixos-vm\n";
            return 0;
        }
        if (argc != 3) {
            std::cerr << "usage: node-conformance <nixos-host|nixos-vm>\n";
            return 2;
        }
        sovereign::node::NodeExecutionAdapter adapter;
        const std::string adapter_name = argv[2];
        if (adapter_name == "nixos-host")
            adapter = sovereign::node::NodeExecutionAdapter::NixosHost;
        else if (adapter_name == "nixos-vm")
            adapter = sovereign::node::NodeExecutionAdapter::NixosVM;
        else {
            std::cerr << "adapter must be nixos-host or nixos-vm\n";
            return 2;
        }

        // Conformance is read-only: it must never create node or workspace records.
        std::size_t satisfied = 0;
        for (const auto& workspace : sovereign::workspace::StagedBlueprints()) {
            const auto record = nodes.FindByName("local-" + workspace.slug);
            if (!record.Ok() || record.value.workspace_name != workspace.slug ||
                record.value.health != sovereign::node::NodeHealth::Unknown ||
                record.value.last_heartbeat_unix != 0) {
                std::cerr << "workspace metadata conformance unavailable: "
                          << workspace.slug << "\n";
                return 1;
            }
            const auto contract = nodes.GetLocalNodeContract(record.value.id);
            if (!contract.Ok() ||
                contract.value.workspace_slug != workspace.slug ||
                !sovereign::workspace::IsValidWorkspaceContract(contract.value)) {
                std::cerr << "workspace metadata conformance failed: "
                          << workspace.slug << "\n";
                return 1;
            }
            ++satisfied;
        }
        sovereign::node::NodeConformanceProfile profile;
        profile.adapter = adapter;
        profile.name = adapter_name;
        profile.operating_system = sovereign::node::kNixos2611OperatingSystemOption;
        profile.os_version = sovereign::node::kNixos2611OperatingSystemVersion;
        profile.substrate = adapter_name;
        profile.profile_path = "profiles/" + adapter_name;
        profile.data_dir = "data/" + adapter_name;
        profile.tools_profile = "tools/" + adapter_name;
        profile.environment_profile = "environments/" + adapter_name;
        if (!sovereign::node::IsValidNodeConformanceProfile(profile)) {
            std::cerr << "NixOS adapter profile invalid\n";
            return 1;
        }
        std::cout << "adapter_contract=" << sovereign::node::Name(adapter)
                  << " nixos_option=26.11 metadata_contracts_satisfied=" << satisfied
                  << " runtime_instances=0 network_policy=declared_only"
                  << " runtime_verified=false isolation_enforced=false\n";
        return satisfied == 16 ? 0 : 1;
    }
    if (cmd == "node-terminal" && argc >= 3) {
        const auto terminal_gate = host.Gate().RequireForAction("execute");
        if (!terminal_gate.allowed) {
            sovereign::audit::AuditEntry blocked;
            blocked.category = "federation";
            blocked.action = "node.terminal.blocked";
            blocked.subject = argv[2];
            blocked.detail = terminal_gate.reason;
            (void)host.Audit().Append(blocked);
            std::cerr << "capability_denied id=" << terminal_gate.capability_id
                      << " reason=" << terminal_gate.reason << "\n";
            host.Close();
            return 3;
        }
        std::string node;
        std::string decision_hex;
        std::string rcmd;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else if (node.empty())
                node = value;
            else {
                if (!rcmd.empty()) rcmd.push_back(' ');
                rcmd += value;
            }
        }
        if (node.empty()) {
            std::cerr << "usage: node-terminal [--decision-id HEX] <node> [command...]\n";
            host.Close();
            return 2;
        }
        auto nr = host.Nodes().FindByName(node);
        if (!nr.Ok()) { std::cerr << "node not found\n"; host.Close(); return 1; }
        if (!nr.value.workspace_name.empty()) {
            sovereign::audit::AuditEntry blocked;
            blocked.category = "federation";
            blocked.action = "node.terminal.workspace_runtime_unavailable";
            blocked.subject = node;
            blocked.detail = "workspace=" + nr.value.workspace_name;
            (void)host.Audit().Append(blocked);
            std::cerr << "workspace_runtime_unavailable workspace="
                      << nr.value.workspace_name << "\n";
            host.Close();
            return 4;
        }
        const std::string summary = node + ":" + (rcmd.empty() ? "interactive" : rcmd);
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.terminal", summary, error);
            std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close();
            return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.terminal", summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            host.Close();
            return 3;
        }
        sovereign::audit::AuditEntry ae;
        ae.category = "federation";
        ae.action = "node.terminal";
        ae.subject = node;
        ae.detail = summary + " decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        host.Close();
        std::string tgt = nr.value.endpoint;
        if (tgt == "local" || tgt.rfind("local://", 0) == 0 || tgt.rfind("127.0.0.1", 0) == 0)
        {
            return RunProgram(rcmd.empty()
                ? std::vector<std::string>{"bash"}
                : std::vector<std::string>{"bash", "-lc", rcmd}) == 0 ? 0 : 1;
        }
        auto col = tgt.find(':'); if (col != std::string::npos) tgt = tgt.substr(0, col);
        if (!IsSafeSshTarget(tgt))
        {
            std::cerr << "invalid SSH target for node terminal\n";
            return 1;
        }
        std::vector<std::string> ssh_args{"ssh", "-o", "BatchMode=yes", tgt};
        if (!rcmd.empty())
        {
            ssh_args.push_back(rcmd);
        }
        return RunProgram(ssh_args) == 0 ? 0 : 1;
    }
    if ((cmd == "node-install-pack" || cmd == "node-install-app") && argc >= 4) {
        bool json = false, legacy_approve = false;
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--json") json = true;
            else if (value == "--approve") legacy_approve = true;
            else if (value == "--decision-id" && i + 1 < argc) decision_hex = argv[++i];
            else args.push_back(value);
        }
        if (legacy_approve) {
            std::cerr << "approval_flag_not_authoritative use --decision-id\n";
            host.Close(); return 3;
        }
        const std::string node = args.size() > 0 ? args.at(0) : "";
        const std::string item = args.size() > 1 ? args.at(1) : "";
        if (node.empty() || item.empty()) {
            std::cerr << "usage: " << cmd << " [--json] [--decision-id HEX] <node> <workspace-or-app>\n";
            host.Close(); return 2;
        }
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            host.Close(); return 3;
        }
        auto nr = host.Nodes().FindByName(node);
        if (!nr.Ok()) { std::cerr << "node not found\n"; host.Close(); return 1; }
        if (!nr.value.workspace_name.empty()) {
            std::cerr << "workspace_runtime_unavailable workspace="
                      << nr.value.workspace_name << "\n";
            host.Close(); return 4;
        }
        const std::string summary = node + ":" + item;
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, cmd, summary, error);
            if (json)
                std::cout << "{\"completed\":false,\"status\":\"pending_approval\",\"node\":\""
                          << JsonEscape(node) << "\",\"item\":\"" << JsonEscape(item)
                          << "\",\"decision_hex\":\"" << pending << "\"}\n";
            else
                std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close(); return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, cmd, summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            host.Close(); return 3;
        }
        std::string target = nr.value.endpoint;
        if (target.rfind("local://", 0) == 0) target = "local:" + target.substr(8);
        else if (target == "local" || target.rfind("127.0.0.1", 0) == 0)
            target = "local:/tmp/sov-node-" + node;
        else { const auto colon = target.find(':'); if (colon != std::string::npos) target = target.substr(0, colon); }
        const std::string workspace = cmd == "node-install-pack"
            ? item : (nr.value.workspace_name.empty() ? "personal" : nr.value.workspace_name);
        const std::string extra = cmd == "node-install-app" ? item : "";
        const std::string script = std::filesystem::exists("scripts/sovereign-install-pack.sh")
            ? "scripts/sovereign-install-pack.sh"
            : (std::filesystem::exists("../scripts/sovereign-install-pack.sh")
                ? "../scripts/sovereign-install-pack.sh" : "sovereign-install-pack");
        const auto process_result = RunBashScriptCaptured(
            script, {target, workspace, extra}, "SOVEREIGN_INSTALL_APPROVED", "1");
        const int rc = process_result.started ? process_result.exit_code : 127;
        const bool installed = process_result.Ok() &&
            process_result.stdout_data.find("PACK_INSTALLED") != std::string::npos;
        const bool manifest_written = process_result.Ok() &&
            process_result.stdout_data.find("PACK_MANIFEST_WRITTEN") != std::string::npos;
        const std::string install_state = installed ? "installed" :
            manifest_written ? "manifest_only" : "not_installed";
        const std::string status = installed ? "success" :
            manifest_written ? "manifest_only" : "failed";
        sovereign::audit::AuditEntry ae;
        ae.category = "federation"; ae.action = cmd; ae.subject = node;
        ae.detail = "workspace=" + workspace + " item=" + item + " decision=" + decision_hex +
                    " package_install_state=" + install_state;
        (void)host.Audit().Append(ae);
        if (json)
            std::cout << "{\"completed\":" << (rc == 0 ? "true" : "false")
                      << ",\"status\":\"" << status
                      << "\",\"workspace_runtime_installed\":false,\"package_manifest_written\":"
                      << (manifest_written ? "true" : "false")
                      << ",\"node_host_packages_installed\":"
                      << (installed ? "true" : "false")
                      << ",\"package_install_state\":\"" << install_state << "\""
                      << ",\"install_enabled\":" << (installed ? "true" : "false")
                      << ",\"script_output\":\"" << JsonEscape(process_result.stdout_data) << "\""
                      << ",\"script_error\":\"" << JsonEscape(process_result.error) << "\""
                      << ",\"node\":\"" << JsonEscape(node) << "\",\"item\":\""
                      << JsonEscape(item) << "\"}\n";
        else
            std::cout << "completed=" << (rc == 0 ? 1 : 0)
                      << " package_install_state=" << install_state
                      << " node_host_packages_installed=" << (installed ? 1 : 0)
                      << " package_manifest_written=" << (manifest_written ? 1 : 0) << "\n";
        host.Close(); return rc == 0 ? 0 : 1;
    }
    if (cmd == "node-apply-profile" && argc >= 4) {
        bool json = false, legacy_approve = false;
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--json") json = true;
            else if (value == "--approve") legacy_approve = true;
            else if (value == "--decision-id" && i + 1 < argc) decision_hex = argv[++i];
            else args.push_back(value);
        }
        if (legacy_approve) {
            std::cerr << "approval_flag_not_authoritative use --decision-id\n";
            host.Close(); return 3;
        }
        const std::string node = args.size() > 0 ? args.at(0) : "";
        const std::string slug = args.size() > 1 ? args.at(1) : "";
        const auto* blueprint = sovereign::workspace::FindBlueprint(slug);
        auto nr = host.Nodes().FindByName(node);
        if (!blueprint || !nr.Ok()) { std::cerr << "node or blueprint not found\n"; host.Close(); return 1; }
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            host.Close(); return 3;
        }
        const std::string summary = node + "->" + blueprint->slug;
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.apply_profile", summary, error);
            if (json)
                std::cout << "{\"profile_bound\":false,\"runtime_provisioned\":false,\"status\":\"pending_approval\",\"node\":\""
                          << JsonEscape(node) << "\",\"blueprint\":\"" << JsonEscape(slug)
                          << "\",\"decision_hex\":\"" << pending << "\"}\n";
            else std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close(); return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.apply_profile", summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            host.Close(); return 3;
        }
        for (const auto& capability : blueprint->capabilities) {
            const auto cap_gate = host.Gate().Require(capability);
            if (!cap_gate.allowed) {
                std::cerr << "capability_denied id=" << capability
                          << " reason=" << cap_gate.reason << "\n";
                host.Close(); return 3;
            }
        }
        const auto bind = host.Nodes().BindWorkspace(nr.value.id, blueprint->slug);
        if (!bind.Ok()) { std::cerr << "workspace bind failed\n"; host.Close(); return 1; }
        const auto set_caps = host.Nodes().SetCapabilities(nr.value.id, blueprint->capabilities);
        if (!set_caps.Ok()) { std::cerr << "capability assignment failed\n"; host.Close(); return 1; }
        sovereign::audit::AuditEntry ae; ae.category = "federation"; ae.action = "node.apply_profile";
        ae.subject = node; ae.detail = "blueprint=" + blueprint->slug + " decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        if (json)
            std::cout << "{\"profile_bound\":true,\"runtime_provisioned\":false,\"status\":\"contract_only\",\"node\":\""
                      << JsonEscape(node) << "\",\"blueprint\":\"" << JsonEscape(blueprint->slug)
                      << "\",\"capabilities\":" << blueprint->capabilities.size() << "}\n";
        else
            std::cout << "profile_bound=1 runtime_provisioned=0 status=contract_only node="
                      << node << " blueprint=" << blueprint->slug << "\n";
        host.Close(); return 0;
    }
    if (cmd == "node-auto-assign" && argc >= 3) {
        bool json = false, legacy_approve = false;
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--json") json = true;
            else if (value == "--approve") legacy_approve = true;
            else if (value == "--decision-id" && i + 1 < argc) decision_hex = argv[++i];
            else args.push_back(value);
        }
        if (legacy_approve) {
            std::cerr << "approval_flag_not_authoritative use --decision-id\n";
            host.Close(); return 3;
        }
        const std::string name = args.empty() ? "" : args[0];
        const std::string hint = args.size() > 1 ? args[1] : "federated_worker";
        auto nr = host.Nodes().FindByName(name);
        if (!nr.Ok()) { std::cerr << "node not found\n"; host.Close(); return 1; }
        const std::string ws = (hint.find("intel") != std::string::npos || hint.find("ai") != std::string::npos)
            ? "intelligence" : ((hint.find("robot") != std::string::npos) ? "robotics" : "development");
        const std::vector<std::string> caps = (ws == "intelligence")
            ? std::vector<std::string>{"model.chat", "host.sys"}
            : std::vector<std::string>{"host.sys"};
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            host.Close(); return 3;
        }
        const std::string summary = name + "->" + ws;
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.auto_assign", summary, error);
            if (json) std::cout << "{\"assigned\":false,\"status\":\"pending_approval\",\"node\":\""
                                << JsonEscape(name) << "\",\"proposed_workspace\":\"" << ws
                                << "\",\"decision_hex\":\"" << pending << "\"}\n";
            else std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close(); return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.auto_assign", summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            host.Close(); return 3;
        }
        for (const auto& capability : caps) {
            const auto cap_gate = host.Gate().Require(capability);
            if (!cap_gate.allowed) {
                std::cerr << "capability_denied id=" << capability
                          << " reason=" << cap_gate.reason << "\n";
                host.Close(); return 3;
            }
        }
        const auto bind = host.Nodes().BindWorkspace(nr.value.id, ws);
        if (!bind.Ok()) { std::cerr << "workspace bind failed\n"; host.Close(); return 1; }
        const auto set_caps = host.Nodes().SetCapabilities(nr.value.id, caps);
        if (!set_caps.Ok()) { std::cerr << "capability assignment failed\n"; host.Close(); return 1; }
        sovereign::audit::AuditEntry ae; ae.category = "federation"; ae.action = "node.auto_assign";
        ae.subject = name; ae.detail = "workspace=" + ws + " decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        if (json) std::cout << "{\"assigned\":true,\"status\":\"contract_only\",\"runtime_provisioned\":false,\"node\":\""
                            << JsonEscape(name) << "\",\"workspace\":\"" << ws << "\"}\n";
        else std::cout << "assigned=1 status=contract_only runtime_provisioned=0 node="
                       << name << " workspace=" << ws << "\n";
        host.Close(); return 0;
    }
    if (cmd == "node-provision" && argc >= 4) {
        bool json = false, legacy_approve = false;
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--json") json = true;
            else if (value == "--approve") legacy_approve = true;
            else if (value == "--decision-id" && i + 1 < argc) decision_hex = argv[++i];
            else args.push_back(value);
        }
        if (legacy_approve) {
            std::cerr << "approval_flag_not_authoritative use --decision-id\n";
            host.Close(); return 3;
        }
        if (args.size() < 2) {
            std::cerr << "usage: node-provision [--json] [--decision-id HEX] <target> <node-name>\n";
            host.Close(); return 2;
        }
        const std::string target = args[0];
        const std::string name = args[1];
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            host.Close(); return 3;
        }
        const std::string summary = name + "@" + target;
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.provision", summary, error);
            if (json) std::cout << "{\"binaries_installed\":false,\"runtime_agent_started\":false,\"workspace_runtime_provisioned\":false,\"status\":\"pending_approval\",\"node_name\":\""
                                << JsonEscape(name) << "\",\"target\":\"" << JsonEscape(target)
                                << "\",\"decision_hex\":\"" << pending << "\"}\n";
            else std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close(); return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.provision", summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            host.Close(); return 3;
        }
        const std::string script = std::filesystem::exists("scripts/sovereign-node-install.sh")
            ? "scripts/sovereign-node-install.sh"
            : (std::filesystem::exists("../scripts/sovereign-node-install.sh")
                ? "../scripts/sovereign-node-install.sh" : "sovereign-node-install");
        sovereign::audit::AuditEntry ae; ae.category = "federation"; ae.action = "node.provision";
        ae.subject = name; ae.detail = "target=" + target + " decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        host.Close();
        const int rc = RunBashScript(script, {target, name}, "SOVEREIGN_CLI", argv[0], true);
        if (json) std::cout << "{\"binaries_installed\":" << (rc == 0 ? "true" : "false")
                            << ",\"runtime_agent_started\":false,\"workspace_runtime_provisioned\":false,\"node_name\":\""
                            << JsonEscape(name) << "\",\"target\":\"" << JsonEscape(target)
                            << "\",\"authority\":\"owner_approved_binary_install\"}\n";
        else std::cout << "binaries_installed=" << (rc == 0 ? 1 : 0)
                       << " runtime_agent_started=0 workspace_runtime_provisioned=0 node=" << name << "\n";
        return rc == 0 ? 0 : 1;
    }
    if (cmd == "node-register-local") {
        if (argc < 3) { std::cerr << "usage: node-register-local <name>\n"; return 2; }
        auto r = nodes.RegisterLocal(argv[2]);
        if (!r.Ok()) { std::cerr << "register failed\n"; return 1; }
        std::cout << "node_id=" << sovereign::node::NodeRegistry::IdHex(r.value) << "\n"; return 0;
    }
    if (cmd == "node-register-peer") {
        if (argc < 4) { std::cerr << "usage: node-register-peer <name> <endpoint>\n"; return 2; }
        auto r = nodes.RegisterPeer(argv[2], argv[3]);
        if (!r.Ok()) { std::cerr << "register failed\n"; return 1; }
        std::cout << "node_id=" << sovereign::node::NodeRegistry::IdHex(r.value) << "\n"; return 0;
    }
    if (cmd == "node-list") {
        auto r = nodes.List();
        if (!r.Ok()) { std::cerr << "list failed\n"; return 1; }
        for (const auto& n : r.value)
            std::cout << "name=" << n.name << " kind=" << sovereign::node::KindName(n.kind)
                      << " health=" << sovereign::node::HealthName(n.health)
                      << " ws=" << n.workspace_name << " caps=" << n.capabilities.size() << "\n";
        return 0;
    }
    if (cmd == "node-heartbeat") {
        if (argc < 3) { std::cerr << "usage: node-heartbeat <name>\n"; return 2; }
        const auto f = nodes.FindByName(argv[2]);
        if (!f.Ok()) { std::cerr << "not found\n"; return 1; }
        std::cerr << "health_update=false reason=authenticated_runtime_agent_unavailable node="
                  << argv[2] << "\n";
        return 4;
    }
    if (cmd == "node-bind") {
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else
                args.push_back(value);
        }
        if (args.size() != 2) {
            std::cerr << "usage: node-bind [--decision-id HEX] <name> <workspace>\n";
            return 2;
        }
        const std::string summary = args[0] + "->" + args[1];
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            return 3;
        }
        auto f = nodes.FindByName(args[0]);
        if (!f.Ok()) { std::cerr << "not found\n"; return 1; }
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.bind_workspace", summary, error);
            std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.bind_workspace", summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            return 3;
        }
        if (!nodes.BindWorkspace(f.value.id, args[1]).Ok()) {
            std::cerr << "bind failed\n";
            return 1;
        }
        sovereign::audit::AuditEntry ae;
        ae.category = "federation"; ae.action = "node.bind_workspace";
        ae.subject = args[0]; ae.detail = summary + " decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        std::cout << "name=" << args[0] << " workspace=" << args[1] << "\n";
        return 0;
    }
    if (cmd == "node-contract-set") {
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else
                args.push_back(value);
        }
        if (args.size() < 3 || args.size() > 10) {
            std::cerr << "usage: node-contract-set [--decision-id HEX] <node-name> <workspace> <container|sandbox|vm> [profile-path] [data-dir] [os] [os-version] [substrate] [tools-profile] [environment-profile]\n";
            return 2;
        }
        const std::string node_name = args[0];
        sovereign::node::LocalNodeContract contract;
        contract.workspace_slug = args[1];
        const std::string kind = args[2];
        if (kind == "container")
            contract.kind = sovereign::node::LocalNodeKind::Container;
        else if (kind == "sandbox")
            contract.kind = sovereign::node::LocalNodeKind::Sandbox;
        else if (kind == "vm")
            contract.kind = sovereign::node::LocalNodeKind::VM;
        else {
            std::cerr << "kind must be container, sandbox, or vm\n";
            return 2;
        }
        contract.profile_path = args.size() >= 4
            ? args[3]
            : (std::filesystem::path("profiles") / contract.workspace_slug).generic_string();
        contract.data_dir = args.size() >= 5
            ? args[4]
            : (std::filesystem::path("data") / contract.workspace_slug / node_name).generic_string();
        contract.operating_system = args.size() >= 6
            ? args[5]
            : sovereign::node::kNixos2611OperatingSystemOption;
        contract.os_version = args.size() >= 7
            ? args[6]
            : sovereign::node::kNixos2611OperatingSystemVersion;
        contract.substrate = args.size() >= 8 ? args[7] : kind;
        contract.tools_profile = args.size() >= 9
            ? args[8]
            : (std::filesystem::path("tools") / contract.workspace_slug).generic_string();
        contract.environment_profile = args.size() >= 10
            ? args[9]
            : (std::filesystem::path("environments") / contract.workspace_slug).generic_string();
        contract.migration_source = "single-machine";
        contract.storage_identity = "workspace-" + contract.workspace_slug;
        if (!sovereign::workspace::IsValidWorkspaceContract(contract)) {
            std::cerr << "invalid workspace contract\n";
            return 2;
        }
        auto node = host.Nodes().FindByName(node_name);
        if (!node.Ok()) { std::cerr << "node not found\n"; return 1; }
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            return 3;
        }
        std::string summary;
        for (const auto& value : args) {
            if (!summary.empty()) summary.push_back('|');
            summary += value;
        }
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.contract.set", summary, error);
            std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.contract.set", summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            return 3;
        }
        if (!host.Nodes().SetLocalNodeContract(node.value.id, contract).Ok()) {
            std::cerr << "contract set failed\n";
            return 1;
        }
        if (!host.Nodes().BindWorkspace(node.value.id, contract.workspace_slug).Ok()) {
            std::cerr << "workspace bind failed\n";
            return 1;
        }
        sovereign::audit::AuditEntry ae;
        ae.category = "federation"; ae.action = "node.contract.set";
        ae.subject = node_name; ae.detail = summary + " decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        std::cout << "node_contract_set=1\n";
        return 0;
    }
    if (cmd == "node-contract-get") {
        if (argc != 3) {
            std::cerr << "usage: node-contract-get <node-name>\n";
            return 2;
        }
        auto node = host.Nodes().FindByName(argv[2]);
        if (!node.Ok()) { std::cerr << "node not found\n"; return 1; }
        auto contract = host.Nodes().GetLocalNodeContract(node.value.id);
        if (!contract.Ok()) { std::cerr << "contract not found\n"; return 1; }
        std::cout << "workspace=" << contract.value.workspace_slug
                  << " kind=" << sovereign::node::KindName(contract.value.kind)
                  << " profile=" << contract.value.profile_path
                  << " data_dir=" << contract.value.data_dir
                  << " os=" << contract.value.operating_system << ':'
                  << contract.value.os_version
                  << " substrate=" << contract.value.substrate
                  << " tools=" << contract.value.tools_profile
                  << " environment=" << contract.value.environment_profile
                  << " migration=" << sovereign::node::Name(
                         contract.value.migration_state)
                  << " migration_source=" << contract.value.migration_source
                  << " migration_target=" << contract.value.migration_target
                  << " storage_identity=" << contract.value.storage_identity
                  << " network_none=" << (contract.value.network_none ? 1 : 0)
                  << " authority=" << (contract.value.authority ? 1 : 0) << "\n";
        return 0;
    }
    if (cmd == "node-migration-complete") {
        std::cerr << "workspace_migration_unavailable reason=data_transfer_adapter_missing\n";
        return 4;
    }
    if (cmd == "node-migration-prepare") {
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else
                args.push_back(value);
        }
        if (args.size() != 2) {
            std::cerr << "usage: node-migration-prepare [--decision-id HEX] <workspace> <target-node>\n";
            return 2;
        }
        const std::string summary = args[0] + "->" + args[1];
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            return 3;
        }
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.workspace_migration.prepare", summary, error);
            std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.workspace_migration.prepare",
                                 summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            return 3;
        }
        const auto result = nodes.PrepareWorkspaceMigration(args[0], args[1]);
        if (!result.Ok()) {
            std::cerr << "workspace migration plan failed\n";
            return 1;
        }
        sovereign::audit::AuditEntry ae;
        ae.category = "federation"; ae.action = "node.workspace_migration.prepare";
        ae.subject = args[0]; ae.detail = summary + " decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        std::cout << "workspace=" << args[0]
                  << " migration=prepared target=" << args[1]
                  << " metadata_only=true\n";
        return 0;
    }
    if (cmd == "node-core-promotion-status") {
        if (argc != 2) {
            std::cerr << "usage: node-core-promotion-status\n";
            return 2;
        }
        const auto promotion = nodes.GetCorePromotionMetadata();
        if (!promotion.Ok()) {
            std::cerr << "core promotion metadata unavailable\n";
            return 1;
        }
        std::cout << "core_state=" << sovereign::node::Name(promotion.value.state)
                  << " source=" << promotion.value.source_location
                  << " target=" << promotion.value.target_node
                  << " continuity=" << promotion.value.continuity_identity
                  << " identity_continuity="
                  << (promotion.value.identity_continuity ? 1 : 0)
                  << " governance_continuity="
                  << (promotion.value.governance_continuity ? 1 : 0) << "\n";
        return 0;
    }
    if (cmd == "node-core-promotion-complete") {
        std::cerr << "runtime_adapter_unavailable: core promotion cannot be completed by registry metadata\n";
        return 4;
    }
    if (cmd == "node-core-promotion-plan") {
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else
                args.push_back(value);
        }
        if (args.size() != 1) {
            std::cerr << "usage: node-core-promotion-plan [--decision-id HEX] <peer-node>\n";
            return 2;
        }
        const std::string target = args[0];
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            return 3;
        }
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.core_promotion.plan", target, error);
            std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.core_promotion.plan", target, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            return 3;
        }
        const auto result = nodes.PlanCorePromotion(target);
        if (!result.Ok()) {
            std::cerr << "core promotion plan failed\n";
            return 1;
        }
        sovereign::audit::AuditEntry ae;
        ae.category = "federation"; ae.action = "node.core_promotion.plan";
        ae.subject = target; ae.detail = "decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        std::cout << "core_promotion=planned target=" << target << "\n";
        return 0;
    }
    if (cmd == "node-caps") {
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else
                args.push_back(value);
        }
        if (args.size() != 2) {
            std::cerr << "usage: node-caps [--decision-id HEX] <name> <cap,cap,...>\n";
            return 2;
        }
        auto f = nodes.FindByName(args[0]);
        if (!f.Ok()) { std::cerr << "not found\n"; return 1; }
        std::vector<std::string> caps;
        std::string cur;
        for (char c : args[1]) {
            if (c == ',') { if (!cur.empty()) caps.push_back(cur); cur.clear(); }
            else cur.push_back(c);
        }
        if (!cur.empty()) caps.push_back(cur);
        if (caps.empty()) { std::cerr << "capability list is empty\n"; return 2; }
        const auto provision_gate = host.Gate().RequireForAction("provision");
        if (!provision_gate.allowed) {
            std::cerr << "capability_denied id=" << provision_gate.capability_id
                      << " reason=" << provision_gate.reason << "\n";
            return 3;
        }
        for (const auto& capability : caps) {
            const auto gate = host.Gate().Require(capability);
            if (!gate.allowed) {
                std::cerr << "capability_denied id=" << capability
                          << " reason=" << gate.reason << "\n";
                return 3;
            }
        }
        const std::string summary = args[0] + ":" + args[1];
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.set_capabilities", summary, error);
            std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.set_capabilities", summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            return 3;
        }
        if (!nodes.SetCapabilities(f.value.id, caps).Ok()) {
            std::cerr << "caps failed\n";
            return 1;
        }
        sovereign::audit::AuditEntry ae;
        ae.category = "federation"; ae.action = "node.set_capabilities";
        ae.subject = args[0]; ae.detail = summary + " decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        std::cout << "name=" << args[0] << " caps=" << caps.size() << "\n";
        return 0;
    }
    if (cmd == "node-events") {
        auto r = nodes.RecentEvents(30);
        if (!r.Ok()) { std::cerr << "events failed\n"; return 1; }
        for (const auto& e : r.value) std::cout << e << "\n";
        return 0;
    }
    std::cerr << "unknown node command\n";
    return 2;
}
} // namespace

void PrintUsage()
{
    std::cerr
        << "sovereign-cli — local Sovereign host commands\n"
        << "Usage:\n"
        << "  sovereign-cli status\n"
        << "  sovereign-cli bootstrap <name> (password prompted with terminal echo disabled)\n"
        << "  sovereign-cli owner-reset-credential [expected-owner-name] (local service-account recovery; daemon must be stopped)\n"
        << "  sovereign-cli bootstrap-stdin <name> (automation channel; password from stdin)\n"
        << "  sovereign-cli service-create <name>\n"
        << "  sovereign-cli machine-create <name>\n"
        << "  sovereign-cli login <name> (password prompted with terminal echo disabled)\n"
        << "  sovereign-cli login-stdin <name> (password and optional TOTP on stdin)\n"
        << "  sovereign-cli workspace-create <name> <kind>\n"
        << "  sovereign-cli workspace-list\n"
        << "  sovereign-cli workspace-activate <name-or-hex>\n"
        << "  sovereign-cli workspace-suspend <name-or-hex>\n"
        << "  sovereign-cli workspace-status [name]\n"
        << "  sovereign-cli workspace-mode-set <name-or-hex> <normal|free-form|adversarial|health-warn>\n"
        << "  sovereign-cli workspace-mode-reset <name-or-hex>\n"
        << "  sovereign-cli initiative-propose <summary...>\n"
        << "  sovereign-cli initiative-list\n"
        << "  sovereign-cli initiative-accept <id>\n"
        << "  sovereign-cli initiative-status\n"
        << "  sovereign-cli free-form-enter <owner> <workspace>\n"
        << "  sovereign-cli free-form-harvest <session-id> <text...>\n"
        << "  sovereign-cli free-form-exit <session-id>\n"
        << "  sovereign-cli free-form-status <session-id>\n"
        << "  sovereign-cli adversarial-enter <workspace> <mode> --consent\n"
        << "  sovereign-cli adversarial-confirm <session-id>\n"
        << "  sovereign-cli adversarial-exit <session-id>\n"
        << "  sovereign-cli adversarial-status\n"

        << "  sovereign-cli memory-add <tag> <body...>\n"
        << "  sovereign-cli memory-list [tag]\n"
        << "  sovereign-cli memory-delete <record-id>\n"
        << "  sovereign-cli memory-revoke-consent <consent-basis>\n"
        << "  sovereign-cli memory-purge-deleted\n"
        << "  sovereign-cli context-set <owner> <preferences|routines|goals|projects|health> <key> <value...>\n"
        << "  sovereign-cli context-list <owner> [category]\n"
        << "  sovereign-cli context-delete <owner> <id>\n"
        << "  sovereign-cli context-purge <owner>\n"
        << "  sovereign-cli context-export <owner>\n"
        << "  sovereign-cli health-opt-in <owner> <heart_rate|sleep|activity>\n"
        << "  sovereign-cli health-opt-out <owner> [heart_rate|sleep|activity]\n"
        << "  sovereign-cli health-add <owner> <signal> <value>\n"
        << "  sovereign-cli health-notice <owner> <signal>\n"
        << "  sovereign-cli health-retention <owner> <seconds>\n"
        << "  sovereign-cli health-purge <owner>\n"
        << "  sovereign-cli recommend <action> <summary>\n"
        << "  sovereign-cli decision-record <action> <context> <success|failure> <evidence-ref>\n"
        << "  sovereign-cli decision-probability <action> <context>\n"
        << "  sovereign-cli decision-probability-list\n"
        << "  sovereign-cli loop [--auto-approve] <goal...>\n"
        << "  sovereign-cli approve <decision-hex> <reason>\n"
        << "  sovereign-cli reject <decision-hex> <reason>\n"
        << "  sovereign-cli override <decision-hex> <reason>\n"
        << "  sovereign-cli rule-set <action> <auto:0|1> <min-approve-role>\n"
        << "  sovereign-cli logout\n"
        << "  sovereign-cli session-revoke\n"
        << "  sovereign-cli mfa-status\n"
        << "  sovereign-cli mfa-enroll-begin\n"
        << "  sovereign-cli mfa-enroll-confirm <code>\n"
        << "  sovereign-cli mfa-recovery-generate\n"
        << "  sovereign-cli execute <action> <decision-hex> [--mfa <code>]\n"
        << "  sovereign-cli principal-suspend <principal-hex>\n"
        << "  sovereign-cli principal-revoke <principal-hex>\n"
        << "  sovereign-cli operator-create <name> (password prompted securely)\n"
        << "  sovereign-cli operator-create-stdin <name> (automation channel; password from stdin)\n"
        << "  sovereign-cli role-add <principal-hex> <role>\n"
        << "  sovereign-cli role-remove <principal-hex> <role>\n"
        << "  sovereign-cli roles <principal-hex>\n"
        << "  sovereign-cli decision-get <decision-hex>\n"
        << "  sovereign-cli change-credential <old> <new>\n"
        << "  sovereign-cli principals\n"
        << "  sovereign-cli audit-list [category]\n"
        << "  sovereign-cli brief\n"
        << "  sovereign-cli goal-add <priority> <title...>\n"
        << "  sovereign-cli goal-list\n"
        << "  sovereign-cli goal-complete <goal-hex>\n"
        << "  sovereign-cli memory-search <workspace> <query...>\n"
        << "  sovereign-cli workspace-init-domains\n"
        << "  sovereign-cli agent-add-brief [interval-seconds]\n"
        << "  sovereign-cli agent-list\n"
        << "  sovereign-cli agent-tick\n"
        << "  sovereign-cli semantic-add <workspace> <text...>\n"
        << "  sovereign-cli semantic-query <workspace> <text...>\n"
        << "  sovereign-cli domain-show [name]\n"
        << "  sovereign-cli domain-chat <domain> <prompt...>\n"
        << "  sovereign-cli peer-export <dest-dir> --workspace <slug>... [--decision-id HEX]\n"
        << "  sovereign-cli peer-import <bundle-dir> --workspace <slug>... [--decision-id HEX]\n"
        << "  sovereign-cli inspect [section]\n"
        << "  sovereign-cli ask <question...>\n"
        << "  sovereign-cli pending-decisions\n"
        << "  sovereign-cli workspace-runtime-activation-request <provider-id> <key-id> <catalog-sha256> <summary...>\n"
        << "  sovereign-cli archive-store <label> <hash>\n"
        << "  sovereign-cli sync-export <channel> <ref>\n"
        << "  sovereign-cli models\n"
        << "  sovereign-cli chat <prompt...>\n"
        << "  sovereign-cli code-assist [--save] [--json] [--file path]... -- <prompt...>\n"
        << "  sovereign-cli code-assist <prompt...>\n"
        << "  sovereign-cli project-summary [--save] [dir]\n"
        << "  sovereign-cli review-diff [--save] <diff-file>\n"
        << "  sovereign-cli policy-check <role> <action>\n"
        << "  sovereign-cli purpose-list\n"
        << "  sovereign-cli purpose-run <purpose-id> [target] [summary...]\n"
        << "  sovereign-cli memory-rank\n"
        << "  sovereign-cli memory-facet-add <facet> <tag> <body...>\n"
        << "  sovereign-cli memory-facet-list [facet]\n"
        << "  sovereign-cli memory-facet-counts\n"

        << "  sovereign-cli memory-prune <min-score>\n"
        << "  sovereign-cli curious <topic...>\n"
        << "  sovereign-cli curiosity-probe [--json] <probe-action> <topic...>\n"
        << "  sovereign-cli curiosity-propose\n"
        << "  sovereign-cli curiosity-investigate <session-id> --approve <decision-id>\n"
        << "  sovereign-cli curiosity-investigation-list\n"
        << "  sovereign-cli curiosity-investigation-status\n"
        << "  sovereign-cli curiosity-investigation-reintegrate <session-id> <findings...>\n"
        << "  sovereign-cli evolve [--limit N] [path]\n"
        << "  sovereign-cli sandbox-propose [--limit N] [path]\n"
        << "  sovereign-cli sandbox-validate <proposal-id>\n"
        << "  sovereign-cli sandbox-approve <proposal-id> <approver>\n"
        << "  sovereign-cli sandbox-apply <proposal-id>\n"
        << "  sovereign-cli sandbox-rollback <proposal-id> <reason>\n"
        << "  sovereign-cli sandbox-lifecycle\n"
        << "  sovereign-cli plan <goal...>\n"
        << "  sovereign-cli policy-dry-run <role> <action>\n"
        << "  sovereign-cli policy-version\n"
        << "  sovereign-cli policy-rule-set <action> <min-role> <allow|deny>\n"
        << "  sovereign-cli external-request <action> <summary...>\n"
        << "  sovereign-cli external-approve <decision-hex> <reason...>\n"
        << "  sovereign-cli audit-verify\n"
        << "  sovereign-cli secret-put <name> <value>\n"
        << "  sovereign-cli secret-get <name>\n"
        << "  sovereign-cli secret-list\n"
        << "  sovereign-cli secret-exists <name>\n"
        << "  sovereign-cli secret-delete <name>\n"

        << "  sovereign-cli chat-tools <prompt...>\n"
        << "  sovereign-cli execute <action> <decision-hex>\n"
        << "  sovereign-cli capability-seed\n"
        << "  sovereign-cli capability-list\n"
        << "  sovereign-cli capability-enable <id> [--decision-id HEX]\n"
        << "  sovereign-cli capability-disable <id>\n"
        << "  sovereign-cli capability-lock <id>\n"
        << "  sovereign-cli capability-unlock <id> [--decision-id HEX]\n"
        << "  sovereign-cli capability-check <id>\n"
        << "  sovereign-cli node-register-local <name>\n"
        << "  sovereign-cli node-register-peer <name> <endpoint>\n"
        << "  sovereign-cli node-list\n"
        << "  sovereign-cli vtb-request <node-id> [tools] [egress]\n"
        << "  sovereign-cli vtb-approve <node-id>\n"
        << "  sovereign-cli vtb-shadow <node-id>\n"
        << "  sovereign-cli vtb-enroll <node-id>\n"
        << "  sovereign-cli vtb-revoke <node-id>\n"
        << "  sovereign-cli vtb-list\n"
        << "  sovereign-cli vtb-status [node-id]\n"
        << "    VTB uses an explicit owner gate; biometric approval is not used.\n"
        << "    Review VTB audit events with: sovereign-cli audit-list identity\n"
        << "  sovereign-cli node-local-ensure-sixteen [--decision-id HEX] (metadata only; creates no runtime instances)\n"
        << "  sovereign-cli node-conformance <nixos-host|nixos-vm> (read-only metadata check; no runtime proof)\n"
        << "  sovereign-cli node-conformance-list\n"
        << "  sovereign-cli node-heartbeat <name> (authenticated runtime agent required)\n"
        << "  sovereign-cli node-bind [--decision-id HEX] <name> <workspace>\n"
                << "  sovereign-cli node-contract-set [--decision-id HEX] <node-name> <workspace> <container|sandbox|vm> [profile-path] [data-dir] [os] [os-version] [substrate] [tools-profile] [environment-profile]\n"
                << "  sovereign-cli node-contract-get <node-name>\n"
                << "  sovereign-cli node-migration-prepare [--decision-id HEX] <workspace> <target-node>\n"
                << "  sovereign-cli node-migration-complete <workspace> <target-node> (runtime adapter required)\n"
                << "  sovereign-cli node-core-promotion-status\n"
                << "  sovereign-cli node-core-promotion-plan [--decision-id HEX] <peer-node>\n"
                << "  sovereign-cli node-core-promotion-complete <peer-node> (runtime adapter required)\n"
        << "  sovereign-cli node-caps [--decision-id HEX] <name> <cap,cap,...>\n"
        << "  sovereign-cli node-events\n"
                << "  sovereign-cli workspace-contract-list\n"
                << "  sovereign-cli capability-gate-check <action-or-id>\n"
                << "  sovereign-cli desktop-status [--json]\n"
                << "  sovereign-cli session-ensure [--json]\n"
                << "  sovereign-cli plan-route [--json] <workspace> <action>\n"
                << "  sovereign-cli node-execute [--json] [--decision-id HEX] <workspace> <action> [payload...]\n"
                << "  sovereign-cli core-backup [--json] <snapshot-dir> (prompts securely; env override for automation)\n"
                << "  sovereign-cli core-restore [--json] <snapshot-dir> (prompts securely; env override for automation)\n"
                << "  sovereign-cli migration-export [--json] <bundle-path> [workspace-slug...]\n"
                << "  sovereign-cli migration-verify [--json] <bundle-path>\n"
                << "  sovereign-cli migration-import [--json] <bundle-path> [target-data-root]\n"
                << "  sovereign-cli profile-check [--json]\n"
                << "  sovereign-cli fleet-status [--json]\n"
                << "  sovereign-cli node-replace [--json] <workspace> <new-node-name> [endpoint]\n"
                << "  sovereign-cli verify-outcome [--json] <action> <expected> <observed...>\n"
                << "  sovereign-cli goal-execute [--json] <workspace> <goal...>\n"
                << "  sovereign-cli curiosity-probe [--json] <probe-action> <topic...>\n"
                << "  sovereign-cli curiosity-propose\n"
                << "  sovereign-cli curiosity-investigate <session-id> --approve <decision-id>\n"
                << "  sovereign-cli curiosity-investigation-list\n"
                << "  sovereign-cli curiosity-investigation-status\n"
                << "  sovereign-cli curiosity-investigation-reintegrate <session-id> <findings...>\n"
                << "  sovereign-cli inventory-sync [--apps a,b,c]\n"
                << "  sovereign-cli app-check [--json] <app-id>\n"
                << "  sovereign-cli purpose-seed\n"
                << "  sovereign-cli purpose-inspect [--json] <purpose-id>\n"
                << "  sovereign-cli desktop-drive [--json] [--allow-headless] <op> <app> [payload...]\n"
                << "  sovereign-cli voice-route [--json] <speak|listen|intent> [--stdin|utterance...]\n"
                << "  sovereign-cli doctor [--json] [--fix]\n"
                << "  sovereign-cli os2-lab-status [--json]\n"
                << "Env: SOVEREIGN_DATA_ROOT, SOVEREIGN_RECOVERY_PASSPHRASE (non-interactive recovery key), OLLAMA_HOST, SOVEREIGN_OLLAMA_MODEL\n";
}

std::string ToHex(const std::array<std::uint8_t, 16>& b)
{
    static constexpr char k[] = "0123456789abcdef";
    std::string o(32, '0');
    for (std::size_t i = 0; i < 16; ++i)
    {
        o[i * 2] = k[(b[i] >> 4) & 0xF];
        o[i * 2 + 1] = k[b[i] & 0xF];
    }
    return o;
}

std::string JsonEscape(const std::string& input)
{
    std::string out;
    out.reserve(input.size());
    for (char ch : input)
    {
        switch (ch)
        {
            case '\\':
                out += "\\\\";
                break;
            case '"':
                out += "\\\"";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(ch) < 0x20)
                {
                    char buf[7];
                    std::snprintf(buf, sizeof(buf), "\\u%04x",
                                  static_cast<unsigned int>(static_cast<unsigned char>(ch)));
                    out += buf;
                }
                else
                {
                    out += ch;
                }
                break;
        }
    }
    return out;
}

template <typename T>
void PrintIdentityFailure(const std::string& action, const sovereign::identity::Result<T>& result)
{
    std::cerr << action << " failed: "
              << sovereign::identity::IdentityErrorToString(result.error) << '\n';
}

bool FromHex(const std::string& h, std::array<std::uint8_t, 16>& b)
{
    if (h.size() != 32)
        return false;
    auto n = [](char c) {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < 16; ++i)
    {
        int hi = n(h[i * 2]), lo = n(h[i * 2 + 1]);
        if (hi < 0 || lo < 0)
            return false;
        b[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}

std::filesystem::path SessionFilePath(const std::filesystem::path& data_root)
{
    return data_root / "cli_session.hex";
}

void SaveSession(
    const std::filesystem::path& data_root,
    const std::array<std::uint8_t, 16>& session_id)
{
    std::ofstream out(SessionFilePath(data_root), std::ios::trunc);
    out << ToHex(session_id) << '\n';
}

bool LoadSession(
    const std::filesystem::path& data_root,
    std::array<std::uint8_t, 16>& session_id)
{
    std::ifstream in(SessionFilePath(data_root));
    std::string hex;
    if (!(in >> hex))
        return false;
    return FromHex(hex, session_id);
}

bool RestoreFreeFormEngine(
    sovereign::cognitive::FreeFormEngine& engine,
    sovereign::audit::AuditLog& audit)
{
    const auto events = audit.List(std::numeric_limits<std::size_t>::max());
    if (!events.Ok())
        return false;

    for (const auto& event : events.value)
    {
        if (event.category != "cognitive")
            continue;

        if (event.action == "free_form.enter")
        {
            const auto separator = event.detail.find(':');
            if (separator == std::string::npos)
                return false;
            std::size_t owner_size = 0;
            const auto parsed = std::from_chars(
                event.detail.data(), event.detail.data() + separator, owner_size);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != event.detail.data() + separator ||
                event.detail.size() - separator - 1 < owner_size)
                return false;

            const auto owner_start = separator + 1;
            const auto owner = event.detail.substr(owner_start, owner_size);
            const auto workspace = event.detail.substr(owner_start + owner_size);
            if (engine.Activate(owner, workspace).id != event.subject)
                return false;
        }
        else if (event.action == "free_form.harvest")
        {
            if (!engine.Exit(event.subject))
                return false;
        }
        else if (event.action == "free_form.harvest.failed" &&
                 event.detail == "pending=1")
        {
            if (!engine.Harvest(event.subject))
                return false;
        }
        else if (event.action == "free_form.exit" &&
                 !engine.Exit(event.subject))
        {
            return false;
        }
    }

    return true;
}

sovereign::workspace::Result<sovereign::workspace::WorkspaceModeChange>
SetFreeFormWorkspaceMode(
    sovereign::product::SovereignHost& host,
    const std::string& workspace_name,
    sovereign::workspace::WorkspaceInteractionMode mode)
{
    auto workspace = host.Workspace().FindByName(workspace_name);
    if (!workspace.Ok())
    {
        sovereign::workspace::Result<sovereign::workspace::WorkspaceModeChange> result;
        result.error = workspace.error;
        return result;
    }

    auto changed = host.Workspace().SetInteractionMode(workspace.value.id, mode);
    if (!changed.Ok())
        return changed;

    sovereign::audit::AuditEntry entry;
    entry.category = "workspace";
    entry.action = "workspace.mode.change";
    entry.subject = changed.value.workspace_name;
    entry.detail = std::string("previous=") +
        sovereign::workspace::WorkspaceService::ModeName(changed.value.previous_mode) +
        " current=" +
        sovereign::workspace::WorkspaceService::ModeName(changed.value.current_mode);
    (void)host.Audit().Append(entry);
    return changed;
}

struct AdversarialSession
{
    std::string id;
    std::string workspace;
    sovereign::cognitive::AdversarialMode mode{
        sovereign::cognitive::AdversarialMode::Pressure};
    bool active{false};
    bool pending{false};
};

const char* AdversarialModeName(sovereign::cognitive::AdversarialMode mode)
{
    using sovereign::cognitive::AdversarialMode;
    switch (mode)
    {
    case AdversarialMode::Pressure: return "pressure";
    case AdversarialMode::RedTeam: return "red-team";
    case AdversarialMode::DevilAdvocate: return "devil-advocate";
    case AdversarialMode::StressTest: return "stress-test";
    }
    return "pressure";
}

std::optional<sovereign::cognitive::AdversarialMode>
ParseAdversarialMode(const std::string& value)
{
    using sovereign::cognitive::AdversarialMode;
    if (value == "pressure") return AdversarialMode::Pressure;
    if (value == "red-team") return AdversarialMode::RedTeam;
    if (value == "devil-advocate") return AdversarialMode::DevilAdvocate;
    if (value == "stress-test") return AdversarialMode::StressTest;
    return std::nullopt;
}

std::string EncodeAdversarialSessionDetail(const AdversarialSession& session)
{
    return std::to_string(session.workspace.size()) + ":" + session.workspace +
           ":" + AdversarialModeName(session.mode);
}

bool DecodeAdversarialSessionDetail(
    const std::string& detail,
    AdversarialSession& session)
{
    const auto separator = detail.find(':');
    if (separator == std::string::npos)
        return false;
    std::size_t workspace_size = 0;
    const auto parsed = std::from_chars(
        detail.data(), detail.data() + separator, workspace_size);
    if (parsed.ec != std::errc{} || parsed.ptr != detail.data() + separator ||
        workspace_size > detail.size() - separator - 1)
        return false;
    const auto workspace_start = separator + 1;
    const auto mode_separator = workspace_start + workspace_size;
    if (mode_separator >= detail.size() || detail[mode_separator] != ':')
        return false;
    session.workspace = detail.substr(workspace_start, workspace_size);
    const auto mode = ParseAdversarialMode(detail.substr(mode_separator + 1));
    if (!mode)
        return false;
    session.mode = *mode;
    return true;
}

struct AdversarialHistory
{
    sovereign::cognitive::AdversarialEngine engine;
    std::map<std::string, AdversarialSession> sessions;
};

bool RestoreAdversarialHistory(
    sovereign::audit::AuditLog& audit,
    AdversarialHistory& history)
{
    auto events = audit.ListByCategory("adversarial", 10000);
    if (!events.Ok())
        return false;

    for (auto event = events.value.rbegin(); event != events.value.rend(); ++event)
    {
        if (event->action == "adversarial.request")
        {
            AdversarialSession session;
            session.id = event->subject;
            session.pending = DecodeAdversarialSessionDetail(
                event->detail, session);
            if (!session.pending || session.id.empty())
                return false;
            history.sessions[session.id] = std::move(session);
        }
        else if (event->action == "adversarial.enter")
        {
            auto found = history.sessions.find(event->subject);
            if (found == history.sessions.end() ||
                !DecodeAdversarialSessionDetail(event->detail, found->second))
                return false;
            if (!history.engine.ConfirmOutLoud(
                    event->subject,
                    sovereign::cognitive::AdversarialEngine::OutLoudConfirmationPhrase) ||
                history.engine.ProcessPhrase(
                    event->subject,
                    sovereign::cognitive::AdversarialEngine::ActivationPhrase,
                    found->second.mode,
                    true,
                    event->unix_seconds) !=
                    sovereign::cognitive::AdversarialCommandResult::Activated)
                return false;
            found->second.pending = false;
            found->second.active = true;
        }
        else if (event->action == "adversarial.exit")
        {
            auto found = history.sessions.find(event->subject);
            if (found == history.sessions.end() || !found->second.active ||
                history.engine.ProcessPhrase(
                    event->subject,
                    sovereign::cognitive::AdversarialEngine::ExitPhrase,
                    std::nullopt,
                    false,
                    event->unix_seconds) !=
                    sovereign::cognitive::AdversarialCommandResult::Exited)
                return false;
            found->second.active = false;
        }
    }
    return true;
}

sovereign::audit::AuditError AppendAdversarialAudit(
    sovereign::audit::AuditLog& audit,
    const std::string& action,
    const AdversarialSession& session)
{
    sovereign::audit::AuditEntry entry;
    entry.category = "adversarial";
    entry.action = action;
    entry.subject = session.id;
    entry.detail = EncodeAdversarialSessionDetail(session);
    return audit.Append(entry).error;
}


struct CmdTimer
{
    std::filesystem::path data_root;
    std::string cmd;
    std::chrono::steady_clock::time_point t0{
        std::chrono::steady_clock::now()};
    bool active{true};

    ~CmdTimer()
    {
        if (!active || cmd.empty() || cmd == "inspect")
            return;
        using namespace std::chrono;
        const auto ms =
            duration_cast<milliseconds>(steady_clock::now() - t0).count();
        std::error_code ec;
        const auto dir = data_root / "metrics";
        std::filesystem::create_directories(dir, ec);
        std::ofstream out(dir / "cmd_times.log", std::ios::app);
        if (!out)
            return;
        const auto wall = duration_cast<seconds>(
                              system_clock::now().time_since_epoch())
                              .count();
        out << wall << ' ' << cmd << ' ' << ms << '\n';
    }
};

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        PrintUsage();
        return 2;
    }

    sovereign::product::HostConfig cfg;
    cfg.data_root = DefaultDataRoot();
    if (const char* ollama = std::getenv("OLLAMA_HOST");
        ollama != nullptr && ollama[0] != '\0')
    {
        cfg.ollama_base = ollama;
    }

    // Parse an explicit sandbox source path before the host constructs its
    // evolution engines, so the CLI argument takes precedence over ambient cwd.
    if (std::string(argv[1]) == "sandbox-propose")
    {
        for (int i = 2; i < argc; ++i)
        {
            const std::string arg = argv[i];
            if (arg == "--limit" && i + 1 < argc)
            {
                ++i;
                continue;
            }
            cfg.source_root = arg;
        }
    }

    sovereign::product::SovereignHost host(cfg);
    if (argc >= 3 && std::string(argv[1]) == "core-restore")
    {
        bool as_json = false;
        int idx = 2;
        if (std::string(argv[idx]) == "--json" && argc >= 4) { as_json = true; ++idx; }
        const std::filesystem::path snap_dir = argv[idx];
        sovereign::archive::CoreBackupReport rep;
        auto recovery_passphrase = ReadRecoveryPassphrase();
        if (recovery_passphrase.empty())
            rep.detail = "passphrase_missing";
        else
            rep = sovereign::archive::ArchiveService::RestoreCoreSnapshot(
                snap_dir, cfg.data_root, recovery_passphrase.value);
        if (rep.ok && host.Open())
        {
            sovereign::audit::AuditEntry ae;
            ae.category = "ha";
            ae.action = "core-restore";
            ae.subject = snap_dir.string();
            ae.detail = "ok=1 checksum=" + rep.checksum_hex;
            (void)host.Audit().Append(ae);
            host.Close();
        }
        if (as_json)
            std::cout << "{\"ok\":" << (rep.ok ? "true" : "false") << ",\"op\":\"core-restore\",\"files\":" << rep.file_count
                      << ",\"bytes\":" << rep.total_bytes << ",\"checksum\":\"" << rep.checksum_hex << "\",\"detail\":\"" << rep.detail << "\"}\n";
        else
            std::cout << "ok=" << (rep.ok ? "1" : "0") << " op=core-restore files=" << rep.file_count << " checksum=" << rep.checksum_hex << "\n";
        return rep.ok ? 0 : 1;
    }

    const std::string cmd = argv[1];
    if (cmd == "owner-reset-credential")
    {
        if (argc > 3)
        {
            std::cerr << "usage: sovereign-cli owner-reset-credential [expected-owner-name]\n";
            return 2;
        }
#ifndef _WIN32
        struct stat root_status{};
        struct stat parent_status{};
        const auto data_parent = cfg.data_root.parent_path();
        if (::geteuid() == 0 || ::lstat(cfg.data_root.c_str(), &root_status) != 0 ||
            !S_ISDIR(root_status.st_mode) || root_status.st_uid != ::geteuid() ||
            (root_status.st_mode & 0022) != 0 ||
            data_parent.empty() || ::lstat(data_parent.c_str(), &parent_status) != 0 ||
            !S_ISDIR(parent_status.st_mode) || parent_status.st_uid != ::geteuid() ||
            (parent_status.st_mode & 0022) != 0)
        {
            std::cerr << "owner recovery denied: run as the data-root service account; root and ordinary users are not accepted\n";
            return 3;
        }
#else
        std::cerr << "owner recovery is supported only on POSIX hosts\n";
        return 3;
#endif
        if (!host.Open())
        {
            std::cerr << "owner recovery blocked: host is busy or restore recovery is unsafe; stop sovereign-daemon.service and retry\n";
            return 1;
        }

        const auto owner = host.Identity().GetOwnerForRecovery();
        if (!owner.Ok())
        {
            PrintIdentityFailure("owner-reset-credential", owner);
            host.Close();
            return 1;
        }
        std::cout << "owner_name=" << owner.value.display_name
                  << " owner_id=" << ToHex(owner.value.id.bytes) << '\n';
        if (argc == 3 && std::string(argv[2]) != owner.value.display_name)
        {
            std::cerr << "owner recovery failed: supplied Owner name does not match the stored Owner\n";
            host.Close();
            return 2;
        }

        auto owner_confirmation = ReadHiddenInput("Confirm Owner display name: ");
        auto secret = ReadHiddenInput("Create new Owner password: ");
        auto confirmation = ReadHiddenInput("Confirm new Owner password: ");
        if (owner_confirmation.empty() || owner_confirmation.value != owner.value.display_name ||
            secret.empty() || confirmation.empty() || secret.value != confirmation.value)
        {
            std::cerr << "owner recovery failed: confirmation mismatch or empty input\n";
            host.Close();
            return 2;
        }

        const auto identity_dir = cfg.data_root / "identity";
        std::error_code ec;
        if (!std::filesystem::is_directory(identity_dir, ec) || ec)
        {
            std::cerr << "owner recovery failed: authoritative identity directory unavailable\n";
            host.Close();
            return 1;
        }
        for (std::filesystem::directory_iterator it(identity_dir, ec), end;
             !ec && it != end; it.increment(ec))
        {
            if (!std::filesystem::is_regular_file(it->symlink_status(ec)) || ec)
            {
                std::cerr << "owner recovery refused: identity directory contains a non-regular entry\n";
                host.Close();
                return 1;
            }
        }
        if (ec)
        {
            std::cerr << "owner recovery failed: identity directory inspection failed\n";
            host.Close();
            return 1;
        }

        const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        const auto backup_path = cfg.data_root.parent_path() /
            ("identity-recovery-" + std::to_string(stamp) + "-" + std::to_string(::getpid()));
        if (std::filesystem::exists(backup_path, ec) || ec)
        {
            std::cerr << "owner recovery refused: backup destination already exists or cannot be inspected\n";
            host.Close();
            return 1;
        }
        std::filesystem::copy(identity_dir, backup_path,
            std::filesystem::copy_options::recursive, ec);
        if (ec)
        {
            std::cerr << "owner recovery failed: identity backup could not be created\n";
            host.Close();
            return 1;
        }
        for (std::filesystem::directory_iterator it(backup_path, ec), end;
             !ec && it != end; it.increment(ec))
        {
            if (!std::filesystem::is_regular_file(it->symlink_status(ec)) || ec)
            {
                std::cerr << "owner recovery refused: backup contains a non-regular entry\n";
                host.Close();
                return 1;
            }
            std::filesystem::permissions(it->path(),
                std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                std::filesystem::perm_options::replace, ec);
            if (ec)
            {
                std::cerr << "owner recovery failed: backup file permissions could not be secured; backup="
                          << backup_path << '\n';
                host.Close();
                return 1;
            }
        }
        if (ec)
        {
            std::cerr << "owner recovery failed: backup inspection failed; backup="
                      << backup_path << '\n';
            host.Close();
            return 1;
        }
        std::filesystem::permissions(backup_path, std::filesystem::perms::owner_all,
            std::filesystem::perm_options::replace, ec);
        if (ec)
        {
            std::cerr << "owner recovery failed: backup directory permissions could not be secured; backup="
                      << backup_path << '\n';
            host.Close();
            return 1;
        }

        const auto reset = host.Identity().ResetOwnerCredentialForRecovery(
            owner.value.display_name, secret.value);
        if (!reset.Ok())
        {
            PrintIdentityFailure("owner-reset-credential", reset);
            std::cerr << "identity backup=" << backup_path << '\n';
            host.Close();
            return 1;
        }

        sovereign::audit::AuditEntry entry;
        entry.category = "identity";
        entry.action = "owner_credential_reset_local_recovery";
        entry.actor = reset.value;
        entry.subject = owner.value.display_name;
        entry.detail = "local service-account recovery; all Owner sessions revoked; backup=" + backup_path.string();
        const auto audit_result = host.Audit().Append(entry);
        std::cout << "credential_reset=1 owner_id=" << ToHex(reset.value.bytes)
                  << " backup=" << backup_path << '\n';
        if (!audit_result.Ok())
            std::cerr << "warning: recovery audit append failed\n";
        host.Close();
        return 0;
    }
    bool host_opened = false;
    if (cmd != "migration-import")
    {
        if (!host.Open())
        {
            std::cerr << "failed to open host at " << cfg.data_root << '\n';
            return 1;
        }
        host_opened = true;
    }
    {
        int _sov_l2 = TryCapabilityAndNodeCommands(host, argc, argv, cmd);
        if (_sov_l2 >= 0) return _sov_l2;
    }

    CmdTimer cmd_timer{cfg.data_root, cmd};

    if (cmd == "decision-record" || cmd == "decision-probability" ||
        cmd == "decision-probability-list")
    {
        const bool valid_arguments =
            (cmd == "decision-record" && argc == 6) ||
            (cmd == "decision-probability" && argc == 4) ||
            (cmd == "decision-probability-list" && argc == 2);
        if (!valid_arguments)
        {
            std::cerr << "invalid decision probability command arguments\n";
            host.Close();
            return 2;
        }

        const auto data_directory = host.DataRoot() / "decision-probability";
        sovereign::cognitive::DecisionEngine decisions;
        if (!decisions.Open(data_directory).Ok())
        {
            std::cerr << "decision probability storage unavailable\n";
            host.Close();
            return 1;
        }

        auto print_probability = [](const sovereign::cognitive::DecisionProbability& probability,
                                    bool include_key) {
            if (include_key)
                std::cout << "action=" << probability.action
                          << " context=" << probability.context << ' ';
            std::cout << "probability=" << probability.probability
                      << " confidence=" << probability.confidence
                      << " uncertainty=" << probability.uncertainty
                      << " evidence_count="
                      << (probability.successes + probability.failures) << '\n';
        };

        int result_code = 0;
        if (cmd == "decision-record")
        {
            const std::string action = argv[2];
            const std::string context = argv[3];
            const std::string outcome = argv[4];
            const std::string evidence_ref = argv[5];
            if ((outcome != "success" && outcome != "failure") ||
                action.empty() || context.empty() || evidence_ref.empty())
            {
                std::cerr << "invalid decision record\n";
                result_code = 2;
            }
            else
            {
                const auto recorded = decisions.RecordOutcome(
                    action, context, outcome == "success", evidence_ref);
                if (!recorded.Ok())
                {
                    std::cerr << "decision record failed\n";
                    result_code = 1;
                }
                else
                {
                    const auto probability = decisions.Estimate(action, context);
                    if (!probability.Ok())
                    {
                        std::cerr << "decision probability estimate failed\n";
                        result_code = 1;
                    }
                    else
                    {
                        print_probability(probability.value, false);
                    }
                }
            }
        }
        else if (cmd == "decision-probability")
        {
            const auto probability = decisions.Estimate(argv[2], argv[3]);
            if (!probability.Ok())
            {
                std::cerr << "decision probability estimate failed\n";
                result_code = 1;
            }
            else
            {
                print_probability(probability.value, false);
            }
        }
        else
        {
            const auto outcomes_file = data_directory / "decision_outcomes.dat";
            std::ifstream input(outcomes_file, std::ios::binary);
            std::string line;
            std::set<std::pair<std::string, std::string>> keys;
            auto decode_hex = [](const std::string& encoded, std::string& decoded) {
                if (encoded.size() % 2 != 0)
                    return false;
                auto nibble = [](char value) -> int {
                    if (value >= '0' && value <= '9') return value - '0';
                    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
                    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
                    return -1;
                };
                decoded.clear();
                decoded.reserve(encoded.size() / 2);
                for (std::size_t i = 0; i < encoded.size(); i += 2)
                {
                    const int high = nibble(encoded[i]);
                    const int low = nibble(encoded[i + 1]);
                    if (high < 0 || low < 0)
                        return false;
                    decoded.push_back(static_cast<char>((high << 4) | low));
                }
                return true;
            };

            if (!input || !std::getline(input, line))
            {
                std::cerr << "decision probability list failed\n";
                result_code = 1;
            }
            else
            {
                while (std::getline(input, line))
                {
                    const auto first = line.find('|');
                    const auto second = first == std::string::npos
                        ? std::string::npos : line.find('|', first + 1);
                    const auto third = second == std::string::npos
                        ? std::string::npos : line.find('|', second + 1);
                    std::string action;
                    std::string context;
                    if (first == std::string::npos || second == std::string::npos ||
                        third == std::string::npos ||
                        !decode_hex(line.substr(first + 1, second - first - 1), action) ||
                        !decode_hex(line.substr(second + 1, third - second - 1), context))
                    {
                        std::cerr << "decision probability list failed\n";
                        result_code = 1;
                        break;
                    }
                    keys.emplace(std::move(action), std::move(context));
                }

                if (result_code == 0 && input.bad())
                {
                    std::cerr << "decision probability list failed\n";
                    result_code = 1;
                }
                if (result_code == 0 && keys.empty())
                    std::cout << "no decision probabilities recorded\n";
                for (const auto& [action, context] : keys)
                {
                    const auto probability = decisions.Estimate(action, context);
                    if (!probability.Ok())
                    {
                        std::cerr << "decision probability estimate failed\n";
                        result_code = 1;
                        break;
                    }
                    print_probability(probability.value, true);
                }
            }
        }

        (void)decisions.Close();
        host.Close();
        return result_code;
    }

    if (cmd == "health-opt-in" || cmd == "health-opt-out" ||
        cmd == "health-add" || cmd == "health-notice" ||
        cmd == "health-retention" || cmd == "health-purge")
    {
        const bool valid_arguments =
            (cmd == "health-opt-in" && argc == 4) ||
            (cmd == "health-opt-out" && (argc == 3 || argc == 4)) ||
            ((cmd == "health-notice" || cmd == "health-retention") && argc == 4) ||
            (cmd == "health-add" && argc == 5) ||
            (cmd == "health-purge" && argc == 3);
        if (!valid_arguments)
        {
            std::cerr << "invalid health command arguments\n";
            host.Close();
            return 2;
        }

        const std::string owner = argv[2];
        sovereign::cognitive::HealthEngine health;
        if (health.Open(host.DataRoot() / "health") !=
            sovereign::cognitive::HealthError::Ok)
        {
            std::cerr << "health storage unavailable\n";
            host.Close();
            return 1;
        }

        auto finish_health_command = [&](int result) {
            host.Close();
            return result;
        };
        auto audit_health = [&](const std::string& action,
                                const std::string& detail) {
            sovereign::audit::AuditEntry entry;
            entry.category = "health";
            entry.action = action;
            entry.subject = owner;
            entry.detail = detail;
            return host.Audit().Append(entry).Ok();
        };
        auto health_error = [](sovereign::cognitive::HealthError error) {
            using sovereign::cognitive::HealthError;
            switch (error)
            {
            case HealthError::Ok: return "ok";
            case HealthError::InvalidArgument: return "invalid_argument";
            case HealthError::UnsupportedSignal: return "unsupported_signal";
            case HealthError::NotOptedIn: return "not_opted_in";
            case HealthError::NotFound: return "not_found";
            case HealthError::NotOpen: return "not_open";
            case HealthError::StorageFailure: return "storage_failure";
            }
            return "unknown";
        };
        auto fail_health = [&](const std::string& reason) {
            std::cerr << "health command failed: " << reason << '\n';
            return finish_health_command(1);
        };

        if (cmd == "health-opt-in" || cmd == "health-opt-out")
        {
            const bool opt_in = cmd == "health-opt-in";
            std::vector<std::string> signals;
            if (opt_in || argc == 4)
                signals.emplace_back(argv[3]);
            else
                signals = {"heart_rate", "sleep", "activity"};

            for (const auto& signal : signals)
            {
                const auto result = opt_in
                    ? health.OptIn(owner, signal)
                    : health.OptOut(owner, signal);
                if (!opt_in && result == sovereign::cognitive::HealthError::NotFound)
                    continue;
                if (result != sovereign::cognitive::HealthError::Ok)
                {
                    if (result == sovereign::cognitive::HealthError::UnsupportedSignal)
                        return fail_health("unsupported signal (ECG is not supported)");
                    return fail_health(health_error(result));
                }
            }
            const std::string action = opt_in ? "opt_in" : "opt_out";
            const std::string detail = "signal=" +
                (opt_in || argc == 4 ? signals.front() : "all");
            if (!audit_health(action, detail))
                return fail_health("audit_append_failed");
            std::cout << "owner=" << owner << " signal="
                      << (opt_in || argc == 4 ? signals.front() : "all")
                      << " opted_in=" << (opt_in ? 1 : 0) << '\n';
            return finish_health_command(0);
        }

        if (cmd == "health-add")
        {
            double value = 0.0;
            const std::string value_text = argv[4];
            const auto parsed = std::from_chars(
                value_text.data(), value_text.data() + value_text.size(), value);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != value_text.data() + value_text.size() ||
                !std::isfinite(value))
            {
                std::cerr << "invalid health reading value\n";
                return finish_health_command(2);
            }
            const std::string signal_name = argv[3];
            const auto now = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
            const auto result = health.AddReading(
                owner, {signal_name, value, now});
            if (!result.Ok())
            {
                if (result.error == sovereign::cognitive::HealthError::UnsupportedSignal)
                    return fail_health("unsupported signal (ECG is not supported)");
                return fail_health(health_error(result.error));
            }
            if (!audit_health("reading", "signal=" + signal_name))
                return fail_health("audit_append_failed");
            std::cout << "owner=" << owner << " signal=" << signal_name
                      << " recorded=1\n";
            return finish_health_command(0);
        }

        if (cmd == "health-notice")
        {
            const std::string signal_name = argv[3];
            const auto now = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
            const auto result = health.WarnOnlyNotice(
                owner, {signal_name, 0.0, now});
            if (!result.Ok())
            {
                if (result.error == sovereign::cognitive::HealthError::UnsupportedSignal)
                    return fail_health("unsupported signal (ECG is not supported)");
                return fail_health(health_error(result.error));
            }
            if (!audit_health("notice", "signal=" + signal_name + " warn_only=1"))
                return fail_health("audit_append_failed");
            std::cout << "owner=" << owner << " signal=" << signal_name
                      << " warn_only=1 notice=" << result.value.text << '\n';
            return finish_health_command(0);
        }

        if (cmd == "health-retention")
        {
            std::uint64_t seconds = 0;
            const std::string seconds_text = argv[3];
            const auto parsed = std::from_chars(
                seconds_text.data(), seconds_text.data() + seconds_text.size(), seconds);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != seconds_text.data() + seconds_text.size())
            {
                std::cerr << "invalid health retention seconds\n";
                return finish_health_command(2);
            }
            const auto result = health.SetRetention(owner, seconds);
            if (result != sovereign::cognitive::HealthError::Ok)
                return fail_health(health_error(result));
            std::cout << "owner=" << owner
                      << " retention_seconds=" << seconds << '\n';
            return finish_health_command(0);
        }

        const auto result = health.PurgeOwner(owner);
        if (!result.Ok())
            return fail_health(health_error(result.error));
        if (!audit_health("purge", "deleted_count=" + std::to_string(result.value)))
            return fail_health("audit_append_failed");
        std::cout << "owner=" << owner
                  << " deleted_count=" << result.value << '\n';
        return finish_health_command(0);
    }

    if (cmd == "context-set" || cmd == "context-list" ||
        cmd == "context-delete" || cmd == "context-purge" ||
        cmd == "context-export")
    {
        const std::string owner = argc >= 3 ? argv[2] : "";
        auto append_context_audit = [&](const std::string& action,
                                        const std::string& detail) {
            sovereign::audit::AuditEntry entry;
            entry.category = "personal_context";
            entry.action = action;
            entry.subject = owner;
            entry.detail = detail;
            return host.Audit().Append(entry).Ok();
        };
        auto finish_context_command = [&](int result) {
            host.Close();
            return result;
        };
        auto usage_error = [&]() {
            std::cerr << "invalid personal context command arguments\n";
            const bool audited = append_context_audit(
                "context.command.failed", "reason=invalid_arguments");
            return finish_context_command(audited ? 2 : 1);
        };
        auto category_name = [](sovereign::cognitive::PersonalContextCategory category) {
            using sovereign::cognitive::PersonalContextCategory;
            switch (category)
            {
            case PersonalContextCategory::Preferences: return "preferences";
            case PersonalContextCategory::Routines: return "routines";
            case PersonalContextCategory::Goals: return "goals";
            case PersonalContextCategory::Projects: return "projects";
            case PersonalContextCategory::Health: return "health";
            }
            return "unknown";
        };
        auto parse_category = [](const std::string& value)
            -> std::optional<sovereign::cognitive::PersonalContextCategory> {
            using sovereign::cognitive::PersonalContextCategory;
            if (value == "preferences") return PersonalContextCategory::Preferences;
            if (value == "routines") return PersonalContextCategory::Routines;
            if (value == "goals") return PersonalContextCategory::Goals;
            if (value == "projects") return PersonalContextCategory::Projects;
            if (value == "health") return PersonalContextCategory::Health;
            return std::nullopt;
        };
        if ((cmd == "context-set" && argc < 6) ||
            (cmd == "context-list" && argc != 3 && argc != 4) ||
            (cmd == "context-delete" && argc != 4) ||
            ((cmd == "context-purge" || cmd == "context-export") && argc != 3))
            return usage_error();

        std::optional<sovereign::cognitive::PersonalContextCategory> requested_category;
        if (cmd == "context-set")
            requested_category = parse_category(argv[3]);
        else if (cmd == "context-list" && argc == 4)
            requested_category = parse_category(argv[3]);
        if ((cmd == "context-set" || (cmd == "context-list" && argc == 4)) &&
            !requested_category)
            return usage_error();

        sovereign::cognitive::PersonalContextStore context;
        if (context.Open(host.DataRoot() / "personal_context") !=
            sovereign::cognitive::PersonalContextError::Ok)
        {
            std::cerr << "personal context storage unavailable\n";
            (void)append_context_audit(
                "context.command.failed", "reason=storage_unavailable");
            return finish_context_command(1);
        }

        auto fail_context_command = [&](const std::string& reason) {
            std::cerr << "personal context command failed: " << reason << '\n';
            (void)append_context_audit(
                "context.command.failed", "reason=" + reason);
            return finish_context_command(1);
        };
        if (cmd == "context-set")
        {
            std::string value;
            for (int i = 5; i < argc; ++i)
            {
                if (i > 5)
                    value.push_back(' ');
                value += argv[i];
            }
            const auto result = context.SetManual(
                *requested_category, argv[4], value, owner);
            if (!result.Ok())
                return fail_context_command("set_failed");
            const std::string detail = "category=" +
                std::string(category_name(result.value.category)) +
                " source=manual_self_report";
            if (!append_context_audit("context.set", detail))
                return fail_context_command("audit_append_failed");
            std::cout << "id=" << result.value.id
                      << " category=" << category_name(result.value.category)
                      << " source=manual_self_report\n";
            return finish_context_command(0);
        }
        if (cmd == "context-list" || cmd == "context-export")
        {
            const auto result = cmd == "context-export"
                ? context.ExportOwner(owner) : context.List(owner);
            if (!result.Ok())
                return fail_context_command("list_failed");
            std::size_t count = 0;
            for (const auto& entry : result.value)
            {
                if (requested_category &&
                    entry.category != *requested_category)
                    continue;
                ++count;
                std::cout << "id=" << entry.id
                          << " category=" << category_name(entry.category)
                          << " key=" << entry.key
                          << " value=" << entry.value
                          << " source=manual_self_report\n";
            }
            std::string detail = "count=" + std::to_string(count);
            if (requested_category)
                detail += " category=" + std::string(category_name(*requested_category));
            if (!append_context_audit(
                    cmd == "context-export" ? "context.export" : "context.list",
                    detail))
                return fail_context_command("audit_append_failed");
            return finish_context_command(0);
        }
        if (cmd == "context-delete")
        {
            const auto result = context.DeleteEntry(owner, argv[3]);
            if (!result.Ok())
                return fail_context_command("delete_failed");
            if (!append_context_audit("context.delete", "entry_id=" + std::string(argv[3])))
                return fail_context_command("audit_append_failed");
            std::cout << "deleted=" << argv[3] << '\n';
            return finish_context_command(0);
        }

        const auto result = context.PurgeOwner(owner);
        if (!result.Ok())
            return fail_context_command("purge_failed");
        if (!append_context_audit(
                "context.purge", "deleted_count=" + std::to_string(result.value)))
            return fail_context_command("audit_append_failed");
        std::cout << "deleted_count=" << result.value << '\n';
        return finish_context_command(0);
    }

    if (cmd == "initiative-propose" || cmd == "initiative-list"
        || cmd == "initiative-accept" || cmd == "initiative-status")
    {
        if ((cmd == "initiative-propose" && argc < 3)
            || (cmd == "initiative-accept" && argc != 3)
            || ((cmd == "initiative-list" || cmd == "initiative-status")
                && argc != 2))
        {
            std::cerr << "usage: sovereign-cli initiative-propose <summary...>\n"
                      << "       sovereign-cli initiative-list\n"
                      << "       sovereign-cli initiative-accept <id>\n"
                      << "       sovereign-cli initiative-status\n";
            host.Close();
            return 2;
        }

        sovereign::cognitive::InitiativeManager manager;
        if (!manager.Open(host.DataRoot() / "initiatives"))
        {
            std::cerr << "initiative storage unavailable\n";
            host.Close();
            return 1;
        }
        sovereign::cognitive::InitiativeLimits limits;
        limits.hourly_limit = 15;
        limits.quiet_hours.start_hour = 3;
        limits.quiet_hours.start_minute = 0;
        limits.quiet_hours.end_hour = 5;
        limits.quiet_hours.end_minute = 0;
        if (!manager.Configure(limits))
        {
            std::cerr << "initiative policy configuration failed\n";
            (void)manager.Close();
            host.Close();
            return 1;
        }

        auto current_actor = [&]() {
            sovereign::PrincipalId actor{};
            std::array<std::uint8_t, 16> session_bytes{};
            if (LoadSession(cfg.data_root, session_bytes))
            {
                sovereign::identity::SessionId session_id{};
                session_id.bytes = session_bytes;
                const auto session = host.Identity().ValidateSession(session_id);
                if (session.Ok())
                    actor = session.value.principal_id;
            }
            return actor;
        };
        auto append_audit = [&](const std::string& action,
                                const sovereign::PrincipalId& actor,
                                const std::string& subject,
                                const std::string& detail) {
            sovereign::audit::AuditEntry entry;
            entry.category = "initiative";
            entry.action = action;
            entry.actor = actor;
            entry.subject = subject;
            entry.detail = detail;
            return host.Audit().Append(entry);
        };
        auto status_name = [](sovereign::cognitive::ProposalStatus status) {
            switch (status)
            {
            case sovereign::cognitive::ProposalStatus::Proposed: return "proposed";
            case sovereign::cognitive::ProposalStatus::Accepted: return "accepted";
            case sovereign::cognitive::ProposalStatus::Rejected: return "rejected";
            case sovereign::cognitive::ProposalStatus::Expired: return "expired";
            }
            return "unknown";
        };

        if (cmd == "initiative-propose" || cmd == "initiative-accept")
        {
            const auto actor = current_actor();
            if (sovereign::IsNil(actor))
            {
                std::cerr << "active login required\n";
                (void)manager.Close();
                host.Close();
                return 1;
            }

            if (cmd == "initiative-propose")
            {
                std::string summary;
                for (int i = 2; i < argc; ++i)
                {
                    if (i > 2)
                        summary.push_back(' ');
                    summary += argv[i];
                }

                const auto request = append_audit(
                    "initiative.propose.request", actor, "cli", summary);
                if (!request.Ok())
                {
                    std::cerr << "initiative audit append failed\n";
                    (void)manager.Close();
                    host.Close();
                    return 1;
                }
                const std::string evidence_hash =
                    "audit:" + sovereign::ToHex(request.value.bytes);
                const auto proposal = manager.SubmitProposal(
                    actor, summary, evidence_hash);
                if (!proposal.Ok())
                {
                    const char* reason = "invalid_argument";
                    if (proposal.error == sovereign::cognitive::InitiativeError::QuietHours)
                        reason = "quiet_hours";
                    else if (proposal.error == sovereign::cognitive::InitiativeError::RateLimited)
                        reason = "rate_limited";
                    else if (proposal.error == sovereign::cognitive::InitiativeError::StorageFailure)
                        reason = "storage_failure";
                    (void)append_audit(
                        "initiative.propose.denied", actor, "cli", reason);
                    std::cerr << "initiative proposal denied: " << reason << '\n';
                    (void)manager.Close();
                    host.Close();
                    return 1;
                }
                const std::string id = sovereign::ToHex(proposal.value.id.bytes);
                (void)append_audit(
                    "initiative.proposed", actor, id,
                    "evidence=" + evidence_hash);
                std::cout << "proposal_id=" << id << '\n'
                          << "status=" << status_name(proposal.value.status) << '\n'
                          << "evidence=" << proposal.value.evidence_hash << '\n';
                const bool saved = manager.Close();
                host.Close();
                return saved ? 0 : 1;
            }

            sovereign::cognitive::AnalysisId id{};
            if (!sovereign::FromHex(argv[2], id.bytes))
            {
                std::cerr << "invalid initiative id\n";
                (void)manager.Close();
                host.Close();
                return 2;
            }
            const std::string id_hex = sovereign::ToHex(id.bytes);
            const auto request = append_audit(
                "initiative.accept.request", actor, id_hex, "explicit acceptance");
            if (!request.Ok())
            {
                std::cerr << "initiative audit append failed\n";
                (void)manager.Close();
                host.Close();
                return 1;
            }
            if (!manager.MarkProposal(
                    id, sovereign::cognitive::ProposalStatus::Accepted))
            {
                (void)append_audit(
                    "initiative.accept.denied", actor, id_hex, "not found or not proposed");
                std::cerr << "initiative acceptance failed\n";
                (void)manager.Close();
                host.Close();
                return 1;
            }
            (void)append_audit(
                "initiative.accepted", actor, id_hex, "explicit governance acceptance");
            std::cout << "accepted id=" << id_hex << '\n';
            const bool saved = manager.Close();
            host.Close();
            return saved ? 0 : 1;
        }

        const auto proposals = manager.List();
        const auto actor = current_actor();
        if (!append_audit(
                cmd == "initiative-list" ? "initiative.list" : "initiative.status",
                actor, "cli", "count=" + std::to_string(proposals.size())).Ok())
        {
            std::cerr << "initiative audit append failed\n";
            (void)manager.Close();
            host.Close();
            return 1;
        }

        if (cmd == "initiative-list")
        {
            for (const auto& proposal : proposals)
            {
                std::cout << "id=" << sovereign::ToHex(proposal.id.bytes)
                          << " status=" << status_name(proposal.status)
                          << " approved=" << (proposal.approved ? 1 : 0)
                          << " owner=" << sovereign::ToHex(proposal.owner.bytes)
                          << " evidence=" << proposal.evidence_hash
                          << " summary=" << proposal.summary << '\n';
            }
            if (proposals.empty())
                std::cout << "no initiatives\n";
        }
        else
        {
            std::size_t proposed = 0;
            std::size_t accepted = 0;
            std::size_t rejected = 0;
            std::size_t expired = 0;
            for (const auto& proposal : proposals)
            {
                switch (proposal.status)
                {
                case sovereign::cognitive::ProposalStatus::Proposed: ++proposed; break;
                case sovereign::cognitive::ProposalStatus::Accepted: ++accepted; break;
                case sovereign::cognitive::ProposalStatus::Rejected: ++rejected; break;
                case sovereign::cognitive::ProposalStatus::Expired: ++expired; break;
                }
            }
            std::cout << "quiet_hours=03:00-05:00 hourly_limit=15"
                      << " proposals=" << proposals.size()
                      << " proposed=" << proposed
                      << " accepted=" << accepted
                      << " rejected=" << rejected
                      << " expired=" << expired << '\n';
        }
        const bool saved = manager.Close();
        host.Close();
        return saved ? 0 : 1;
    }

    if (cmd == "free-form-enter")
    {
        if (argc != 4 || std::string(argv[2]).empty() ||
            std::string(argv[3]).empty())
        {
            std::cerr << "usage: free-form-enter <owner> <workspace>\n";
            return 2;
        }

        const auto workspace = host.Workspace().FindByName(argv[3]);
        if (!workspace.Ok())
        {
            std::cerr << "workspace not found\n";
            return 1;
        }

        sovereign::cognitive::FreeFormEngine engine;
        if (!RestoreFreeFormEngine(engine, host.Audit()))
        {
            std::cerr << "free-form session history unavailable\n";
            return 1;
        }
        const auto session = engine.Activate(argv[2], workspace.value.name);
        if (!engine.IsActive(session.workspace))
        {
            std::cerr << "free-form activation requires an owner and workspace\n";
            return 1;
        }
        const auto mode_change = SetFreeFormWorkspaceMode(
            host, session.workspace, engine.WorkspaceMode(session.workspace));
        if (!mode_change.Ok())
        {
            (void)engine.Exit(session.id);
            std::cerr << "workspace mode update failed\n";
            return 1;
        }

        sovereign::audit::AuditEntry entry;
        entry.category = "cognitive";
        entry.action = "free_form.enter";
        entry.subject = session.id;
        entry.detail = std::to_string(session.owner.size()) + ":" +
                       session.owner + session.workspace;
        (void)host.Audit().Append(entry);

        std::cout << "session_id=" << session.id
                  << " state=active owner=" << session.owner
                  << " workspace=" << session.workspace << '\n';
        return 0;
    }

    if (cmd == "free-form-harvest")
    {
        if (argc < 4 || std::string(argv[2]).empty())
        {
            std::cerr << "usage: free-form-harvest <session-id> <text...>\n";
            return 2;
        }

        std::string body;
        for (int i = 3; i < argc; ++i)
        {
            if (!body.empty())
                body.push_back(' ');
            body += argv[i];
        }

        sovereign::cognitive::FreeFormEngine engine;
        if (!RestoreFreeFormEngine(engine, host.Audit()))
        {
            std::cerr << "free-form session history unavailable\n";
            return 1;
        }
        const auto pending = engine.Harvest(argv[2]);
        const auto harvested = pending
            ? engine.Harvest(host.Memory(), argv[2], body)
            : sovereign::memory::Result<void>{};
        const bool succeeded = pending && harvested.Ok();
        bool workspace_reset = true;
        if (succeeded)
        {
            const auto session = engine.Status(argv[2]);
            workspace_reset = session &&
                SetFreeFormWorkspaceMode(
                    host, session->workspace,
                    engine.WorkspaceMode(session->workspace)).Ok();
        }

        sovereign::audit::AuditEntry entry;
        entry.category = "cognitive";
        entry.action = succeeded ? "free_form.harvest" : "free_form.harvest.failed";
        entry.subject = argv[2];
        entry.detail = succeeded
            ? "characters=" + std::to_string(body.size()) + " retention=free-form-harvest"
            : (pending ? "pending=1" : "session unavailable or inactive");
        (void)host.Audit().Append(entry);

        if (!succeeded)
        {
            std::cerr << (pending ? "free-form harvest failed\n" : "free-form session unavailable or inactive\n");
            return 1;
        }
        if (!workspace_reset)
        {
            std::cerr << "harvest succeeded but workspace mode reset failed\n";
            return 1;
        }
        std::cout << "session_id=" << argv[2] << " state=closed harvested=1\n";
        return 0;
    }

    if (cmd == "free-form-exit")
    {
        if (argc != 3 || std::string(argv[2]).empty())
        {
            std::cerr << "usage: free-form-exit <session-id>\n";
            return 2;
        }

        sovereign::cognitive::FreeFormEngine engine;
        if (!RestoreFreeFormEngine(engine, host.Audit()))
        {
            std::cerr << "free-form session history unavailable\n";
            return 1;
        }
        const auto session = engine.Status(argv[2]);
        const bool exited = engine.Exit(argv[2]);
        const bool workspace_reset = exited && session &&
            SetFreeFormWorkspaceMode(
                host, session->workspace,
                engine.WorkspaceMode(session->workspace)).Ok();
        sovereign::audit::AuditEntry entry;
        entry.category = "cognitive";
        entry.action = exited ? "free_form.exit" : "free_form.exit.failed";
        entry.subject = argv[2];
        entry.detail = exited
            ? (workspace_reset ? "state=closed workspace_mode=normal"
                               : "state=closed workspace_mode=reset_failed")
            : "session unavailable";
        (void)host.Audit().Append(entry);

        if (!exited)
        {
            std::cerr << "free-form session unavailable\n";
            return 1;
        }
        if (!workspace_reset)
        {
            std::cerr << "free-form exited but workspace mode reset failed\n";
            return 1;
        }
        std::cout << "session_id=" << argv[2] << " state=closed\n";
        return 0;
    }

    if (cmd == "free-form-status")
    {
        if (argc != 3 || std::string(argv[2]).empty())
        {
            std::cerr << "usage: free-form-status <session-id>\n";
            return 2;
        }

        sovereign::cognitive::FreeFormEngine engine;
        if (!RestoreFreeFormEngine(engine, host.Audit()))
        {
            std::cerr << "free-form session history unavailable\n";
            return 1;
        }
        const auto session = engine.Status(argv[2]);
        if (!session)
        {
            std::cerr << "free-form session unavailable\n";
            return 1;
        }

        const char* state = "inactive";
        switch (session->state)
        {
        case sovereign::cognitive::FreeFormState::Inactive: state = "inactive"; break;
        case sovereign::cognitive::FreeFormState::Active: state = "active"; break;
        case sovereign::cognitive::FreeFormState::HarvestPending: state = "harvest-pending"; break;
        case sovereign::cognitive::FreeFormState::Closed: state = "closed"; break;
        }
        std::cout << "session_id=" << session->id
                  << " state=" << state
                  << " owner=" << session->owner
                  << " workspace=" << session->workspace << '\n';
        return 0;
    }

    if (cmd == "adversarial-enter")
    {
        if (argc != 5 || std::string(argv[2]).empty() ||
            std::string(argv[4]) != "--consent")
        {
            std::cerr << "usage: adversarial-enter <workspace> <mode> --consent\n";
            return 2;
        }
        const auto mode = ParseAdversarialMode(argv[3]);
        if (!mode)
        {
            std::cerr << "invalid adversarial mode\n";
            return 2;
        }

        AdversarialHistory history;
        if (!RestoreAdversarialHistory(host.Audit(), history))
        {
            std::cerr << "adversarial session history unavailable\n";
            return 1;
        }
        for (const auto& [id, session] : history.sessions)
        {
            (void)id;
            if (session.active || session.pending)
            {
                std::cerr << "an adversarial session is already active or awaiting confirmation\n";
                return 1;
            }
        }
        if (history.engine.State() == sovereign::cognitive::AdversarialState::Cooldown)
        {
            std::cerr << "adversarial cooldown is active\n";
            return 1;
        }

        const auto workspace = host.Workspace().FindByName(argv[2]);
        if (!workspace.Ok())
        {
            std::cerr << "workspace not found\n";
            return 1;
        }
        if (workspace.value.interaction_mode !=
            sovereign::workspace::WorkspaceInteractionMode::Normal)
        {
            std::cerr << "workspace must be in normal mode before adversarial entry\n";
            return 1;
        }

        using namespace std::chrono;
        AdversarialSession session;
        session.workspace = workspace.value.name;
        session.mode = *mode;
        session.pending = true;
        const auto nonce = duration_cast<microseconds>(
            system_clock::now().time_since_epoch()).count();
        session.id = "adversarial-" + ToHex(workspace.value.id.bytes) + "-" +
                     std::to_string(nonce);
        if (history.engine.ProcessPhrase(
                session.id,
                sovereign::cognitive::AdversarialEngine::ActivationPhrase,
                session.mode,
                true) != sovereign::cognitive::AdversarialCommandResult::ConsentRequired)
        {
            std::cerr << "adversarial activation is unavailable\n";
            return 1;
        }
        if (AppendAdversarialAudit(
                host.Audit(), "adversarial.request", session) !=
            sovereign::audit::AuditError::Ok)
        {
            std::cerr << "adversarial request audit failed\n";
            return 1;
        }
        std::cout << "session_id=" << session.id
                  << " state=pending-confirmation workspace=" << session.workspace
                  << " mode=" << AdversarialModeName(session.mode) << '\n';
        return 0;
    }

    if (cmd == "adversarial-confirm")
    {
        if (argc != 3 || std::string(argv[2]).empty())
        {
            std::cerr << "usage: adversarial-confirm <session-id>\n";
            return 2;
        }
        AdversarialHistory history;
        if (!RestoreAdversarialHistory(host.Audit(), history))
        {
            std::cerr << "adversarial session history unavailable\n";
            return 1;
        }
        auto found = history.sessions.find(argv[2]);
        if (found == history.sessions.end() || !found->second.pending)
        {
            std::cerr << "pending adversarial session not found\n";
            return 1;
        }
        auto workspace = host.Workspace().FindByName(found->second.workspace);
        if (!workspace.Ok() ||
            workspace.value.interaction_mode !=
                sovereign::workspace::WorkspaceInteractionMode::Normal)
        {
            std::cerr << "workspace is unavailable for adversarial entry\n";
            return 1;
        }

        const bool confirmed = history.engine.ConfirmOutLoud(
            found->second.id,
            sovereign::cognitive::AdversarialEngine::OutLoudConfirmationPhrase);
        const auto result = confirmed
            ? history.engine.ProcessPhrase(
                  found->second.id,
                  sovereign::cognitive::AdversarialEngine::ActivationPhrase,
                  found->second.mode,
                  true)
            : sovereign::cognitive::AdversarialCommandResult::ConsentRequired;
        if (result != sovereign::cognitive::AdversarialCommandResult::Activated)
        {
            std::cerr << "adversarial confirmation rejected\n";
            return 1;
        }

        auto changed = host.Workspace().SetInteractionMode(
            workspace.value.id,
            sovereign::workspace::WorkspaceInteractionMode::Adversarial);
        if (!changed.Ok())
        {
            std::cerr << "workspace adversarial mode update failed\n";
            return 1;
        }
        if (AppendAdversarialAudit(
                host.Audit(), "adversarial.enter", found->second) !=
            sovereign::audit::AuditError::Ok)
        {
            (void)host.Workspace().SetInteractionMode(
                workspace.value.id,
                sovereign::workspace::WorkspaceInteractionMode::Normal);
            std::cerr << "adversarial entry audit failed\n";
            return 1;
        }
        std::cout << "session_id=" << found->second.id
                  << " state=active workspace=" << found->second.workspace
                  << " mode=" << AdversarialModeName(found->second.mode)
                  << " phrase=get there\n";
        return 0;
    }

    if (cmd == "adversarial-exit")
    {
        if (argc != 3 || std::string(argv[2]).empty())
        {
            std::cerr << "usage: adversarial-exit <session-id>\n";
            return 2;
        }
        AdversarialHistory history;
        if (!RestoreAdversarialHistory(host.Audit(), history))
        {
            std::cerr << "adversarial session history unavailable\n";
            return 1;
        }
        auto found = history.sessions.find(argv[2]);
        if (found == history.sessions.end() || !found->second.active)
        {
            std::cerr << "active adversarial session not found\n";
            return 1;
        }
        auto workspace = host.Workspace().FindByName(found->second.workspace);
        if (!workspace.Ok() ||
            workspace.value.interaction_mode !=
                sovereign::workspace::WorkspaceInteractionMode::Adversarial)
        {
            std::cerr << "workspace is not in adversarial mode\n";
            return 1;
        }
        if (history.engine.ProcessPhrase(
                found->second.id,
                sovereign::cognitive::AdversarialEngine::ExitPhrase) !=
            sovereign::cognitive::AdversarialCommandResult::Exited)
        {
            std::cerr << "adversarial exit rejected\n";
            return 1;
        }

        auto changed = host.Workspace().SetInteractionMode(
            workspace.value.id,
            sovereign::workspace::WorkspaceInteractionMode::Normal);
        if (!changed.Ok())
        {
            std::cerr << "workspace normal mode reset failed\n";
            return 1;
        }
        if (AppendAdversarialAudit(
                host.Audit(), "adversarial.exit", found->second) !=
            sovereign::audit::AuditError::Ok)
        {
            (void)host.Workspace().SetInteractionMode(
                workspace.value.id,
                sovereign::workspace::WorkspaceInteractionMode::Adversarial);
            std::cerr << "adversarial exit audit failed\n";
            return 1;
        }
        std::cout << "session_id=" << found->second.id
                  << " state=closed workspace_mode=normal phrase=im done\n";
        return 0;
    }

    if (cmd == "adversarial-status")
    {
        if (argc != 2)
        {
            std::cerr << "usage: adversarial-status\n";
            return 2;
        }
        AdversarialHistory history;
        if (!RestoreAdversarialHistory(host.Audit(), history))
        {
            std::cerr << "adversarial session history unavailable\n";
            return 1;
        }
        for (const auto& [id, session] : history.sessions)
        {
            if (session.active)
            {
                std::cout << "session_id=" << id << " state=active"
                          << " workspace=" << session.workspace
                          << " mode=" << AdversarialModeName(session.mode) << '\n';
                return 0;
            }
            if (session.pending)
            {
                std::cout << "session_id=" << id
                          << " state=pending-confirmation"
                          << " workspace=" << session.workspace
                          << " mode=" << AdversarialModeName(session.mode) << '\n';
                return 0;
            }
        }
        if (history.engine.State() == sovereign::cognitive::AdversarialState::Cooldown)
        {
            std::cout << "state=cooldown cooldown_until="
                      << history.engine.CooldownUntil() << '\n';
            return 0;
        }
        std::cout << "state=inactive\n";
        return 0;
    }

    if (cmd == "status")
    {
        const bool json = (argc >= 3 && std::string(argv[2]) == "--json");
        const auto models = host.Models().Health();
        const auto ws = host.Workspace().List();
        const auto ollama = (models.Ok() && models.value) ? "up" : "down";
        const auto workspaces = (ws.Ok() ? ws.value.size() : 0);
        const auto argon2 = sovereign::identity::DescribeArgon2Params();
        const auto embed_model = std::string(
            std::getenv("SOVEREIGN_EMBED_MODEL") && std::getenv("SOVEREIGN_EMBED_MODEL")[0]
                ? std::getenv("SOVEREIGN_EMBED_MODEL")
                : "hash-v1 (Owner-selected embedding model not configured)");

        if (json)
        {
            std::cout << "{\n"
                      << "  \"ok\": true,\n"
                      << "  \"data_root\": \"" << JsonEscape(host.DataRoot().string()) << "\",\n"
                      << "  \"ollama\": \"" << JsonEscape(ollama) << "\",\n"
                      << "  \"workspaces\": " << workspaces << ",\n"
                      << "  \"argon2\": \"" << JsonEscape(argon2) << "\",\n"
                      << "  \"surface\": \"cli-only\",\n"
                      << "  \"sync\": \"peer-bundle\",\n"
                      << "  \"hermes\": \"separate\",\n"
                      << "  \"model\": \"" << JsonEscape(host.DefaultModel()) << "\",\n"
                      << "  \"embed_model\": \"" << JsonEscape(embed_model) << "\"\n"
                      << "}\n";
            host.Close();
            return 0;
        }

        std::cout << "data_root=" << host.DataRoot() << '\n';
        std::cout << "ollama=" << ollama << '\n';
        std::cout << "workspaces=" << workspaces << '\n';
        std::cout << "argon2=" << argon2 << '\n';
        std::cout << "surface=cli-only\n";
        std::cout << "sync=peer-bundle\n";
        std::cout << "hermes=separate\n";
        std::cout << "model=" << host.DefaultModel() << '\n';
        std::cout << "embed_model=" << embed_model << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "purpose-list")
    {
        const auto& packs = host.Purpose().BuiltinPacks();
        if (packs.empty())
        {
            std::cout << "no_purposes\n";
            host.Close();
            return 0;
        }
        for (const auto& pack : packs)
        {
            std::cout << pack.id << " | " << pack.description << " | risk="
                      << static_cast<int>(pack.risk) << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "purpose-run" && argc >= 3)
    {
        {
            auto _d = host.Gate().RequireForAction("purpose-run");
            if (!_d.allowed) {
                host.Purpose().LogAction(argv[2], "purpose_run", "", _d.reason, "blocked");
                std::cerr << "capability_denied id=" << _d.capability_id
                          << " reason=" << _d.reason << "\n";
                host.Close();
                return 3;
            }
        }

        std::string target;
        std::string summary;
        if (argc >= 4)
        {
            target = argv[3];
        }
        if (argc >= 5)
        {
            for (int i = 4; i < argc; ++i)
            {
                if (i > 4)
                    summary.push_back(' ');
                summary += argv[i];
            }
        }

        const auto result = host.Purpose().Run(argv[2], target, summary);
        if (!result.allowed)
        {
            std::cerr << "purpose_run_failed purpose=" << argv[2]
                      << " reason=" << result.reason << '\n';
            host.Close();
            return 1;
        }

        std::cout << "purpose_id=" << result.purpose_id << '\n';
        std::cout << "allowed=1\n";
        std::cout << "status=" << result.reason << '\n';
        std::cout << "steps=" << result.steps.size() << '\n';
        for (std::size_t i = 0; i < result.steps.size(); ++i)
        {
            const auto& step = result.steps[i];
            std::cout << "step" << (i + 1) << " action=" << step.action;
            if (!step.target.empty())
                std::cout << " target=" << step.target;
            std::cout << " allowed=" << (step.allowed ? "1" : "0");
            if (!step.reason.empty())
                std::cout << " reason=" << step.reason;
            std::cout << '\n';
        }
        host.Close();
        return 0;
    }

    auto bootstrap_owner = [&](const std::string& secret) -> int
    {
        auto r = host.Identity().BootstrapOwner(argv[2], secret);
        if (!r.Ok())
        {
            PrintIdentityFailure("bootstrap", r);
            host.Close();
            return 1;
        }
        std::cout << "owner_id=" << ToHex(r.value.bytes) << '\n';
        sovereign::audit::AuditEntry e;
        e.category = "identity";
        e.action = "bootstrap_owner";
        e.actor = r.value;
        e.subject = argv[2];
        e.detail = "owner created";
        static_cast<void>(host.Audit().Append(e));
        host.Close();
        return 0;
    };

    if (cmd == "bootstrap" && argc == 3)
    {
        auto secret = ReadHiddenInput("Create Owner password: ");
        auto confirmation = ReadHiddenInput("Confirm Owner password: ");
        if (secret.empty() || confirmation.empty() || secret.value != confirmation.value)
        {
            std::cerr << "bootstrap failed: password_confirmation_mismatch_or_empty\n";
            host.Close();
            return 2;
        }
        return bootstrap_owner(secret.value);
    }

    if (cmd == "bootstrap-stdin" && argc == 3)
    {
        RecoveryPassphrase secret;
        if (!std::getline(std::cin, secret.value) || secret.empty())
        {
            std::cerr << "bootstrap failed: password_input_required\n";
            host.Close();
            return 2;
        }
        return bootstrap_owner(secret.value);
    }

    if (cmd == "bootstrap" && argc >= 4)
    {
        std::cerr << "bootstrap rejected: password_on_command_line_forbidden; use bootstrap <name> or bootstrap-stdin <name>\n";
        host.Close();
        return 2;
    }

    if (cmd == "login-stdin" && argc >= 3)
    {
        RecoveryPassphrase password;
        RecoveryPassphrase totp;
        if (!std::getline(std::cin, password.value) || password.empty())
        {
            std::cerr << "login failed: password_input_required\n";
            host.Close();
            return 2;
        }
        // The second line is optional and is consumed only when MFA is configured.
        static_cast<void>(std::getline(std::cin, totp.value));
        auto r = totp.empty()
            ? host.Identity().Authenticate(argv[2], password.value)
            : host.Identity().AuthenticateWithMfa(argv[2], password.value, totp.value);
        if (!r.Ok())
        {
            if (r.error == sovereign::identity::IdentityError::MfaRequired)
                std::cerr << "mfa_required: retry with the optional second stdin line containing the TOTP code\n";
            else
                PrintIdentityFailure("login", r);
            host.Close();
            return 1;
        }
        SaveSession(cfg.data_root, r.value.id.bytes);
        sovereign::audit::AuditEntry e;
        e.category = "identity";
        e.action = "login";
        e.actor = r.value.principal_id;
        e.subject = argv[2];
        e.detail = "session issued through stdin credential channel";
        static_cast<void>(host.Audit().Append(e));
        std::cout << "session_id=" << ToHex(r.value.id.bytes) << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "login" && argc == 3)
    {
        auto password = ReadHiddenInput("Owner password: ");
        if (password.empty())
        {
            std::cerr << "login failed: password_input_required\n";
            host.Close();
            return 2;
        }
        auto r = host.Identity().Authenticate(argv[2], password.value);
        if (!r.Ok() && r.error == sovereign::identity::IdentityError::MfaRequired)
        {
            auto totp = ReadHiddenInput("TOTP code: ");
            if (!totp.empty())
                r = host.Identity().AuthenticateWithMfa(argv[2], password.value, totp.value);
        }
        if (!r.Ok())
        {
            PrintIdentityFailure("login", r);
            host.Close();
            return 1;
        }
        std::cout << "session_id=" << ToHex(r.value.id.bytes) << '\n';
        SaveSession(cfg.data_root, r.value.id.bytes);
        sovereign::audit::AuditEntry e;
        e.category = "identity";
        e.action = "login";
        e.actor = r.value.principal_id;
        e.subject = argv[2];
        e.detail = "session issued through hidden terminal prompt";
        static_cast<void>(host.Audit().Append(e));
        host.Close();
        return 0;
    }

    if (cmd == "login" && argc >= 4)
    {
        std::cerr << "login rejected: password_on_command_line_forbidden; use login <name> or login-stdin <name>\n";
        host.Close();
        return 2;
    }

    if (cmd == "workspace-create" && argc >= 4)
    {
        auto r = host.Workspace().Create(argv[2], argv[3]);
        if (!r.Ok())
        {
            std::cerr << "workspace-create failed\n";
            host.Close();
            return 1;
        }
        std::cout << "workspace_id=" << ToHex(r.value.bytes) << '\n';
        host.Close();
        return 0;
    }

    
    if (cmd == "workspace-activate" || cmd == "workspace-suspend" || cmd == "workspace-status"
        || cmd == "workspace-mode-set" || cmd == "workspace-mode-reset")
    {
        auto resolve = [&](const std::string& key) -> sovereign::workspace::Result<sovereign::workspace::Workspace> {
            sovereign::workspace::Result<sovereign::workspace::Workspace> r;
            if (key.size() == 32)
            {
                // try hex via List scan
                auto all = host.Workspace().List();
                if (!all.Ok()) { r.error = all.error; return r; }
                for (const auto& w : all.value)
                {
                    static const char* hx = "0123456789abcdef";
                    std::string h(32, '0');
                    for (size_t i = 0; i < 16; ++i) {
                        h[i*2] = hx[(w.id.bytes[i] >> 4) & 0xF];
                        h[i*2+1] = hx[w.id.bytes[i] & 0xF];
                    }
                    if (h == key) { r.value = w; return r; }
                }
            }
            return host.Workspace().FindByName(key);
        };

        if (cmd == "workspace-status")
        {
            if (argc >= 3)
            {
                auto r = resolve(argv[2]);
                if (!r.Ok()) { std::cerr << "workspace not found\n"; return 1; }
                std::cout << "name=" << r.value.name
                          << " kind=" << r.value.kind
                          << " status=" << sovereign::workspace::WorkspaceService::StatusName(r.value.status)
                          << " mode=" << sovereign::workspace::WorkspaceService::ModeName(r.value.interaction_mode)
                          << "\n";
                return 0;
            }
            auto all = host.Workspace().List();
            if (!all.Ok()) { std::cerr << "list failed\n"; return 1; }
            for (const auto& w : all.value)
            {
                std::cout << "name=" << w.name
                          << " kind=" << w.kind
                          << " status=" << sovereign::workspace::WorkspaceService::StatusName(w.status)
                          << " mode=" << sovereign::workspace::WorkspaceService::ModeName(w.interaction_mode)
                          << "\n";
            }
            return 0;
        }

        if (cmd == "workspace-mode-set" || cmd == "workspace-mode-reset")
        {
            if ((cmd == "workspace-mode-set" && argc < 4)
                || (cmd == "workspace-mode-reset" && argc < 3))
            {
                std::cerr << "usage: " << cmd << (cmd == "workspace-mode-set"
                    ? " <name-or-hex> <normal|free-form|adversarial|health-warn>\n"
                    : " <name-or-hex>\n");
                return 2;
            }

            auto r = resolve(argv[2]);
            if (!r.Ok()) { std::cerr << "workspace not found\n"; return 1; }

            auto mode = sovereign::workspace::WorkspaceInteractionMode::Normal;
            if (cmd == "workspace-mode-set")
            {
                const std::string requested_mode = argv[3];
                if (requested_mode == "free-form")
                    mode = sovereign::workspace::WorkspaceInteractionMode::FreeForm;
                else if (requested_mode == "adversarial")
                    mode = sovereign::workspace::WorkspaceInteractionMode::Adversarial;
                else if (requested_mode == "health-warn")
                    mode = sovereign::workspace::WorkspaceInteractionMode::HealthWarn;
                else if (requested_mode != "normal")
                {
                    std::cerr << "invalid workspace mode\n";
                    return 2;
                }
            }

            auto changed = host.Workspace().SetInteractionMode(r.value.id, mode);
            if (!changed.Ok()) { std::cerr << cmd << " failed\n"; return 1; }

            const auto previous_mode = sovereign::workspace::WorkspaceService::ModeName(
                changed.value.previous_mode);
            const auto current_mode = sovereign::workspace::WorkspaceService::ModeName(
                changed.value.current_mode);
            sovereign::audit::AuditEntry entry;
            entry.category = "workspace";
            entry.action = "workspace.mode.change";
            entry.subject = changed.value.workspace_name;
            entry.detail = std::string("previous=") + previous_mode + " current=" + current_mode;
            (void)host.Audit().Append(entry);

            std::cout << "name=" << changed.value.workspace_name
                      << " previous_mode=" << previous_mode
                      << " mode=" << current_mode << "\n";
            return 0;
        }

        if (argc < 3) {
            std::cerr << "usage: " << cmd << " <name-or-hex>\n";
            return 2;
        }
        auto r = resolve(argv[2]);
        if (!r.Ok()) { std::cerr << "workspace not found\n"; return 1; }
        sovereign::workspace::Result<void> op;
        if (cmd == "workspace-activate")
            op = host.Workspace().Activate(r.value.id);
        else
            op = host.Workspace().Suspend(r.value.id);
        if (!op.Ok()) { std::cerr << cmd << " failed\n"; return 1; }
        auto again = host.Workspace().Get(r.value.id);
        std::cout << "name=" << r.value.name
                  << " status=" << sovereign::workspace::WorkspaceService::StatusName(again.value.status)
                  << "\n";
        return 0;
    }

    if (cmd == "capability-seed" || cmd == "capability-list" || cmd == "capability-enable"
        || cmd == "capability-disable" || cmd == "capability-check")
    {
        sovereign::capability::CapabilityRegistry caps;
        if (caps.Open(host.DataRoot()) != sovereign::capability::CapabilityError::Ok)
        {
            std::cerr << "capability open failed\n";
            return 1;
        }
        
    if (cmd.rfind("node-", 0) == 0)
    {
        // Use the host-owned registry instance. Opening a second registry over
        // the same nodes.dat creates a stale in-memory snapshot; host teardown
        // would otherwise overwrite updates made by this command.
        auto& nodes = host.Nodes();
        if (cmd == "node-register-local")
        {
            if (argc < 3) { std::cerr << "usage: node-register-local <name>\n"; return 2; }
            auto r = nodes.RegisterLocal(argv[2]);
            if (!r.Ok()) { std::cerr << "register failed\n"; return 1; }
            std::cout << "node_id=" << sovereign::node::NodeRegistry::IdHex(r.value) << "\n";
            return 0;
        }
        if (cmd == "node-register-peer")
        {
            if (argc < 4) { std::cerr << "usage: node-register-peer <name> <endpoint>\n"; return 2; }
            auto r = nodes.RegisterPeer(argv[2], argv[3]);
            if (!r.Ok()) { std::cerr << "register failed\n"; return 1; }
            std::cout << "node_id=" << sovereign::node::NodeRegistry::IdHex(r.value) << "\n";
            return 0;
        }
        if (cmd == "node-list")
        {
            auto r = nodes.List();
            if (!r.Ok()) { std::cerr << "list failed\n"; return 1; }
            for (const auto& n : r.value)
            {
                std::cout << "name=" << n.name
                          << " kind=" << sovereign::node::KindName(n.kind)
                          << " health=" << sovereign::node::HealthName(n.health)
                          << " ws=" << n.workspace_name
                          << " caps=" << n.capabilities.size()
                          << "\n";
            }
            return 0;
        }
        if (cmd == "node-heartbeat")
        {
            if (argc < 3) { std::cerr << "usage: node-heartbeat <name>\n"; return 2; }
            auto f = nodes.FindByName(argv[2]);
            if (!f.Ok()) { std::cerr << "not found\n"; return 1; }
            auto r = nodes.Heartbeat(f.value.id);
            if (!r.Ok()) { std::cerr << "heartbeat failed\n"; return 1; }
            std::cout << "name=" << argv[2] << " health=healthy\n";
            return 0;
        }
        if (cmd == "node-bind")
        {
            if (argc < 4) { std::cerr << "usage: node-bind <name> <workspace>\n"; return 2; }
            auto f = nodes.FindByName(argv[2]);
            if (!f.Ok()) { std::cerr << "not found\n"; return 1; }
            auto r = nodes.BindWorkspace(f.value.id, argv[3]);
            if (!r.Ok()) { std::cerr << "bind failed\n"; return 1; }
            std::cout << "name=" << argv[2] << " workspace=" << argv[3] << "\n";
            return 0;
        }
        if (cmd == "node-caps")
        {
            if (argc < 4) { std::cerr << "usage: node-caps <name> <cap,cap,...>\n"; return 2; }
            auto f = nodes.FindByName(argv[2]);
            if (!f.Ok()) { std::cerr << "not found\n"; return 1; }
            std::vector<std::string> caps;
            std::string s = argv[3];
            std::string cur;
            for (char c : s) {
                if (c == ',') { if (!cur.empty()) caps.push_back(cur); cur.clear(); }
                else cur.push_back(c);
            }
            if (!cur.empty()) caps.push_back(cur);
            auto r = nodes.SetCapabilities(f.value.id, caps);
            if (!r.Ok()) { std::cerr << "caps failed\n"; return 1; }
            std::cout << "name=" << argv[2] << " caps=" << caps.size() << "\n";
            return 0;
        }
        if (cmd == "node-events")
        {
            auto r = nodes.RecentEvents(30);
            if (!r.Ok()) { std::cerr << "events failed\n"; return 1; }
            for (const auto& e : r.value) std::cout << e << "\n";
            return 0;
        }
        std::cerr << "unknown node command\n";
        return 2;
    }

    if (cmd == "capability-seed")
        {
            auto r = caps.SeedDefaults();
            if (!r.Ok()) { std::cerr << "seed failed\n"; return 1; }
            std::cout << "seeded_added=" << r.value << "\n";
            return 0;
        }
        if (cmd == "capability-list")
        {
            auto r = caps.List();
            if (!r.Ok()) { std::cerr << "list failed\n"; return 1; }
            if (r.value.empty())
            {
                auto s = caps.SeedDefaults();
                (void)s;
                r = caps.List();
            }
            for (const auto& c : r.value)
            {
                std::cout << "id=" << c.id
                          << " enabled=" << (c.enabled ? 1 : 0)
                          << " source=" << c.source
                          << " desc=" << c.description << "\n";
            }
            return 0;
        }
        if (argc < 3) {
            std::cerr << "usage: " << cmd << " <id>\n";
            return 2;
        }
        std::string id = argv[2];
        if (cmd == "capability-enable" || cmd == "capability-disable")
        {
            auto r = caps.SetEnabled(id, cmd == "capability-enable");
            if (!r.Ok()) { std::cerr << "set failed\n"; return 1; }
            std::cout << "id=" << id << " enabled=" << (cmd == "capability-enable" ? 1 : 0) << "\n";
            return 0;
        }
        auto r = caps.IsEnabled(id);
        if (!r.Ok()) { std::cerr << "check failed\n"; return 1; }
        std::cout << "id=" << id << " enabled=" << (r.value ? 1 : 0) << "\n";
        return 0;
    }

    if (cmd == "workspace-list")
    {
        auto r = host.Workspace().List();
        if (!r.Ok())
        {
            host.Close();
            return 1;
        }
        for (const auto& w : r.value)
        {
            std::cout << ToHex(w.id.bytes) << ' ' << w.name << ' ' << w.kind
                      << ' ' << static_cast<int>(w.status)
                      << " mode=" << sovereign::workspace::WorkspaceService::ModeName(w.interaction_mode)
                      << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "memory-add" && argc >= 4)
    {
        sovereign::memory::MemoryRecord rec;
        rec.tags = {argv[2]};
        std::string body;
        for (int i = 3; i < argc; ++i)
        {
            if (i > 3)
                body.push_back(' ');
            body += argv[i];
        }
        rec.body = body;
        auto r = host.Memory().Append(rec);
        if (!r.Ok())
        {
            std::cerr << "memory-add failed\n";
            host.Close();
            return 1;
        }
        std::cout << "record_id=" << ToHex(r.value.bytes) << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "memory-list")
    {
        const auto global_read = host.Gate().RequireForAction("memory_global_read");
        if (!global_read.allowed)
        {
            std::cerr << "capability_denied id=" << global_read.capability_id
                      << " reason=" << global_read.reason << "\n";
            host.Close(); return 3;
        }
        if (argc >= 3)
        {
            auto r = host.Memory().ListByTag(argv[2]);
            if (!r.Ok())
            {
                std::cerr << "memory-list failed\n";
                host.Close();
                return 1;
            }
            for (const auto& rec : r.value)
            {
                std::cout << ToHex(rec.id.bytes) << ' ' << rec.body << '\n';
            }
        }
        else
        {
            auto r = host.Memory().ListAll();
            if (!r.Ok())
            {
                std::cerr << "memory-list failed\n";
                host.Close();
                return 1;
            }
            for (const auto& rec : r.value)
            {
                std::cout << ToHex(rec.id.bytes) << ' ';
                for (std::size_t i = 0; i < rec.tags.size(); ++i)
                {
                    if (i)
                        std::cout << ',';
                    std::cout << rec.tags[i];
                }
                std::cout << ' ' << rec.body << '\n';
            }
        }
        host.Close();
        return 0;
    }

    if (cmd == "policy-check" && argc >= 4)
    {
        sovereign::PrincipalId id{};
        std::vector<std::string> roles{argv[2]};
        auto r = host.Policy().Evaluate(id, roles, argv[3]);
        if (!r.Ok())
        {
            std::cerr << "policy-check failed\n";
            host.Close();
            return 1;
        }
        std::cout << "effect="
                  << (r.value.effect == sovereign::policy::PolicyEffect::Allow
                          ? "allow"
                          : "deny")
                  << " reason=" << r.value.reason
                  << " version=" << r.value.policy_version
                  << " dry_run=" << (r.value.dry_run ? "1" : "0") << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "policy-dry-run" && argc >= 4)
    {
        sovereign::PrincipalId id{};
        std::vector<std::string> roles{argv[2]};
        auto r = host.Policy().DryRun(id, roles, argv[3]);
        if (!r.Ok())
        {
            std::cerr << "policy-dry-run failed\n";
            host.Close();
            return 1;
        }
        std::cout << "effect="
                  << (r.value.effect == sovereign::policy::PolicyEffect::Allow
                          ? "allow"
                          : "deny")
                  << " reason=" << r.value.reason
                  << " version=" << r.value.policy_version
                  << " dry_run=1\n";
        host.Close();
        return 0;
    }

    if (cmd == "policy-version")
    {
        std::cout << "policy_version=" << host.Policy().Version() << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "policy-rule-set" && argc >= 5)
    {
        sovereign::policy::PolicyRule rule;
        rule.action = argv[2];
        rule.min_role = argv[3];
        rule.effect = (std::string(argv[4]) == "allow")
                          ? sovereign::policy::PolicyEffect::Allow
                          : sovereign::policy::PolicyEffect::Deny;
        auto r = host.Policy().SetRule(rule);
        if (!r.Ok())
        {
            std::cerr << "policy-rule-set failed\n";
            host.Close();
            return 1;
        }
        std::cout << "policy_version=" << host.Policy().Version() << '\n';
        {
            sovereign::audit::AuditEntry e;
            e.category = "policy";
            e.action = "rule_set";
            e.subject = argv[2];
            e.detail = std::string(argv[3]) + " " + argv[4];
            static_cast<void>(host.Audit().Append(e));
        }
        host.Close();
        return 0;
    }

    
    if (cmd == "secret-put" || cmd == "secret-get" || cmd == "secret-list"
        || cmd == "secret-exists" || cmd == "secret-delete")
    {
        sovereign::secrets::SecretManager secrets;
        if (secrets.Open(host.DataRoot()) != sovereign::secrets::SecretError::Ok)
        {
            std::cerr << "secrets open failed\n";
            return 1;
        }
        secrets.SetAuditHook([&](const std::string& action, const std::string& name) {
            sovereign::audit::AuditEntry e;
            e.category = "secrets";
            e.action = action;
            e.subject = name;
            e.detail = "secret_manager";
            (void)host.Audit().Append(e);
        });
        if (cmd == "secret-put")
        {
            if (argc < 4)
            {
                std::cerr << "usage: secret-put <name> <value>\n";
                return 2;
            }
            auto r = secrets.Put(argv[2], argv[3]);
            if (!r.Ok())
            {
                std::cerr << "secret-put failed\n";
                return 1;
            }
            std::cout << "secret_stored name=" << argv[2] << "\n";
            return 0;
        }
        if (cmd == "secret-get")
        {
            if (argc < 3)
            {
                std::cerr << "usage: secret-get <name>\n";
                return 2;
            }
            auto r = secrets.Get(argv[2]);
            if (!r.Ok())
            {
                std::cerr << "secret-get failed\n";
                return 1;
            }
            std::cout << r.value << "\n";
            return 0;
        }
        if (cmd == "secret-list")
        {
            auto r = secrets.List();
            if (!r.Ok())
            {
                std::cerr << "secret-list failed\n";
                return 1;
            }
            for (const auto& m : r.value)
            {
                std::cout << "name=" << m.name << " bytes=" << m.value_bytes
                          << " updated=" << m.updated_unix << "\n";
            }
            return 0;
        }
        if (cmd == "secret-exists")
        {
            if (argc < 3)
            {
                std::cerr << "usage: secret-exists <name>\n";
                return 2;
            }
            auto r = secrets.Exists(argv[2]);
            if (!r.Ok())
            {
                std::cerr << "secret-exists failed\n";
                return 1;
            }
            std::cout << "exists=" << (r.value ? 1 : 0) << "\n";
            return 0;
        }
        if (cmd == "secret-delete")
        {
            if (argc < 3)
            {
                std::cerr << "usage: secret-delete <name>\n";
                return 2;
            }
            auto r = secrets.Delete(argv[2]);
            if (!r.Ok())
            {
                std::cerr << "secret-delete failed\n";
                return 1;
            }
            std::cout << "secret_deleted name=" << argv[2] << "\n";
            return 0;
        }
    }

    if (cmd == "audit-verify")
    {
        auto r = host.Audit().VerifyChain();
        if (!r.Ok())
        {
            std::cerr << "audit-verify failed\n";
            host.Close();
            return 1;
        }
        auto tip = host.Audit().ChainTip();
        std::cout << "audit_chain_ok=" << (r.value ? "1" : "0")
                  << " tip=" << (tip.Ok() ? tip.value : "?") << '\n';
        host.Close();
        return 0;
    }

    
    
    if (cmd == "memory-facet-add" || cmd == "memory-facet-list" || cmd == "memory-facet-counts")
    {
        if (cmd == "memory-facet-list" || cmd == "memory-facet-counts") {
            const auto global_read = host.Gate().RequireForAction("memory_global_read");
            if (!global_read.allowed) {
                std::cerr << "capability_denied id=" << global_read.capability_id
                          << " reason=" << global_read.reason << "\n";
                host.Close(); return 3;
            }
        }
        if (cmd == "memory-facet-counts")
        {
            auto r = host.Memory().CountByFacet();
            if (!r.Ok())
            {
                std::cerr << "memory-facet-counts failed\n";
                return 1;
            }
            for (const auto& c : r.value)
                std::cout << "facet=" << c.facet << " count=" << c.count << "\n";
            return 0;
        }
        if (cmd == "memory-facet-list")
        {
            std::string facet = (argc >= 3) ? argv[2] : "";
            if (facet.empty())
            {
                auto all = host.Memory().ListAll();
                if (!all.Ok())
                {
                    std::cerr << "memory-facet-list failed\n";
                    return 1;
                }
                for (const auto& rec : all.value)
                {
                    auto f = sovereign::memory::FacetFromTags(rec.tags);
                    if (f.empty())
                        continue;
                    std::cout << "facet=" << f << " body=" << rec.body.substr(0, 120) << "\n";
                }
                return 0;
            }
            auto r = host.Memory().ListByFacet(facet);
            if (!r.Ok())
            {
                std::cerr << "memory-facet-list failed (unknown facet?)\n";
                return 1;
            }
            for (const auto& rec : r.value)
                std::cout << "body=" << rec.body << "\n";
            return 0;
        }
        if (cmd == "memory-facet-add")
        {
            if (argc < 5)
            {
                std::cerr << "usage: memory-facet-add <facet> <tag> <body...>\n";
                std::cerr << "facets: constitutional working decision operational knowledge execution\n";
                return 2;
            }
            std::string facet = argv[2];
            if (!sovereign::memory::IsKnownFacet(facet))
            {
                std::cerr << "unknown facet\n";
                return 2;
            }
            std::string tag = argv[3];
            std::string body;
            for (int i = 4; i < argc; ++i)
            {
                if (!body.empty())
                    body.push_back(' ');
                body += argv[i];
            }
            sovereign::memory::MemoryRecord rec;
            rec.tags.push_back(sovereign::memory::FacetTag(facet));
            rec.tags.push_back(tag);
            rec.body = body;
            auto r = host.Memory().Append(rec);
            if (!r.Ok())
            {
                std::cerr << "memory-facet-add failed\n";
                return 1;
            }
            std::cout << "facet=" << facet << " record stored\n";
            return 0;
        }
    }

    if (cmd == "memory-rank")
    {
        const auto global_read = host.Gate().RequireForAction("memory_global_read");
        if (!global_read.allowed) {
            std::cerr << "capability_denied id=" << global_read.capability_id
                      << " reason=" << global_read.reason << "\n";
            host.Close(); return 3;
        }
        auto r = host.Memory().Ranked(20);
        if (!r.Ok())
        {
            std::cerr << "memory-rank failed\n";
            host.Close();
            return 1;
        }
        for (const auto& s : r.value)
        {
            std::cout << "score=" << s.score << " importance=" << s.record.importance
                      << " body=" << s.record.body.substr(0, 80) << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "memory-prune" && argc >= 3)
    {
        const auto global_read = host.Gate().RequireForAction("memory_global_read");
        if (!global_read.allowed) {
            std::cerr << "capability_denied id=" << global_read.capability_id
                      << " reason=" << global_read.reason << "\n";
            host.Close(); return 3;
        }
        double min_score = std::stod(argv[2]);
        auto r = host.Memory().PruneBelow(min_score);
        if (!r.Ok())
        {
            std::cerr << "memory-prune failed\n";
            host.Close();
            return 1;
        }
        std::cout << "removed=" << r.value << '\n';
        {
            sovereign::audit::AuditEntry e;
            e.category = "memory";
            e.action = "prune";
            e.detail = std::string("removed=") + std::to_string(r.value);
            static_cast<void>(host.Audit().Append(e));
        }
        host.Close();
        return 0;
    }

    if (cmd == "memory-importance" && argc >= 4)
    {
        sovereign::memory::RecordId id{};
        // accept hex id
        auto hex = std::string(argv[2]);
        if (hex.size() == 32)
        {
            auto n = [](char c) {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            for (std::size_t i = 0; i < 16; ++i)
            {
                int hi = n(hex[i * 2]), lo = n(hex[i * 2 + 1]);
                if (hi < 0 || lo < 0)
                {
                    std::cerr << "bad record id\n";
                    host.Close();
                    return 1;
                }
                id.bytes[i] = static_cast<std::uint8_t>((hi << 4) | lo);
            }
        }
        double imp = std::stod(argv[3]);
        auto r = host.Memory().SetImportance(id, imp);
        if (!r.Ok())
        {
            std::cerr << "memory-importance failed\n";
            host.Close();
            return 1;
        }
        std::cout << "ok\n";
        host.Close();
        return 0;
    }

    if (cmd == "curious" && argc >= 3)
    {
        std::string topic;
        for (int i = 2; i < argc; ++i)
        {
            if (i > 2)
                topic.push_back(' ');
            topic += argv[i];
        }

        sovereign::PrincipalId actor{};
        auto proposal = host.Curiosity().Propose(actor, topic, {});
        if (!proposal.Ok())
        {
            std::cerr << "curious failed\n";
            host.Close();
            return 1;
        }

        std::cout << "curiosity topic=" << proposal.value.topic << '\n';
        std::cout << "questions=" << proposal.value.questions.size() << '\n';
        for (std::size_t i = 0; i < proposal.value.questions.size(); ++i)
        {
            std::cout << "q" << i + 1 << ": " << proposal.value.questions[i] << '\n';
        }

        const auto queue = host.Curiosity().DiscoveryQueueSnapshot();
        std::cout << "queue_size=" << queue.size() << '\n';
        if (!queue.empty())
        {
            std::cout << "next_queue=" << queue.front().topic << " priority=" << queue.front().priority << '\n';
        }

        const auto graph = host.Curiosity().InterestGraph(3);
        std::cout << "interest_top=" << graph.size() << '\n';
        for (std::size_t i = 0; i < graph.size(); ++i)
        {
            std::cout << "interest" << i + 1 << "=" << graph[i].topic
                      << " score=" << graph[i].score << " mentions=" << graph[i].mentions << '\n';
        }

        sovereign::audit::AuditEntry e;
        e.category = "cognitive";
        e.action = "curiosity";
        e.detail = topic;
        e.subject = std::to_string(proposal.value.questions.size());
        static_cast<void>(host.Audit().Append(e));

        host.Close();
        return 0;
    }

    if (cmd == "evolve")
    {
        std::filesystem::path root = std::filesystem::current_path();
        std::size_t limit = 5;

        for (int i = 2; i < argc; ++i)
        {
            const std::string arg = argv[i];
            if (arg == "--limit" && i + 1 < argc)
            {
                limit = static_cast<std::size_t>(std::stoul(argv[++i]));
                continue;
            }
            root = std::filesystem::path(arg);
        }

        auto candidates = host.Evolution().ScanSystem(root, limit);
        if (candidates.empty())
        {
            std::cout << "no_evolution_candidates\n";
            host.Close();
            return 0;
        }

        std::cout << "evolution_candidates=" << candidates.size() << '\n';
        for (std::size_t i = 0; i < candidates.size(); ++i)
        {
            const auto& c = candidates[i];
            std::cout << "candidate" << i + 1 << " subsystem=" << c.subsystem
                      << " priority=" << c.priority << " path=" << c.file_path << '\n';
            std::cout << "  title=" << c.title << '\n';
            std::cout << "  summary=" << c.summary << '\n';
        }

        sovereign::audit::AuditEntry e;
        e.category = "cognitive";
        e.action = "evolution_scan";
        e.detail = root.string();
        e.subject = std::to_string(candidates.size());
        static_cast<void>(host.Audit().Append(e));

        host.Close();
        return 0;
    }

    if (cmd == "sandbox-propose")
    {
        std::size_t limit = 5;
        for (int i = 2; i < argc; ++i)
        {
            const std::string arg = argv[i];
            if (arg == "--limit" && i + 1 < argc)
            {
                limit = static_cast<std::size_t>(std::stoul(argv[++i]));
            }
        }

        auto sandbox = host.SandboxEvolution();
        auto proposal = sandbox.CreateProposal(limit);
        if (proposal.id.empty())
        {
            std::cerr << "sandbox proposal unavailable: " << proposal.summary << '\n';
            host.Close();
            return 1;
        }
        std::cout << "proposal_id=" << proposal.id << '\n';
        std::cout << "status=" << static_cast<int>(proposal.status) << '\n';
        std::cout << "sandbox_root=" << proposal.sandbox_root.string() << '\n';
        std::cout << "title=" << proposal.title << '\n';
        std::cout << "summary=" << proposal.summary << '\n';
        std::cout << "validation_command=" << proposal.validation_command << '\n';

        sovereign::audit::AuditEntry e;
        e.category = "cognitive/evolution";
        e.action = "sandbox_proposal_created";
        e.detail = proposal.title;
        e.subject = proposal.id;
        static_cast<void>(host.Audit().Append(e));

        host.Close();
        return 0;
    }

    if (cmd == "sandbox-validate")
    {
        if (argc < 3)
        {
            std::cerr << "usage: sovereign-cli sandbox-validate <proposal-id>\n";
            host.Close();
            return 1;
        }

        const std::string proposal_id = argv[2];
        auto sandbox = host.SandboxEvolution();
        const auto proposals = sandbox.PendingProposals();
        const auto it = std::find_if(
            proposals.begin(), proposals.end(),
            [&](const auto& item) { return item.id == proposal_id; });
        if (it == proposals.end())
        {
            std::cerr << "sandbox proposal not found: " << proposal_id << '\n';
            host.Close();
            return 1;
        }

        const bool validated = sandbox.ValidateProposal(*it);
        if (validated)
        {
            std::cout << "sandbox_validated proposal_id=" << proposal_id << '\n';
        }
        else
        {
            std::cerr << "sandbox validation failed for proposal " << proposal_id << '\n';
        }

        sovereign::audit::AuditEntry e;
        e.category = "cognitive/evolution";
        e.action = validated ? "sandbox_validation_passed" : "sandbox_validation_failed";
        e.subject = proposal_id;
        e.detail = validated ? "validation passed" : "validation failed";
        static_cast<void>(host.Audit().Append(e));

        host.Close();
        return validated ? 0 : 1;
    }

    if (cmd == "sandbox-approve")
    {
        if (argc < 4)
        {
            std::cerr << "usage: sovereign-cli sandbox-approve <proposal-id> <approver>\n";
            host.Close();
            return 1;
        }

        const std::string proposal_id = argv[2];
        const std::string approver = argv[3];
        auto sandbox = host.SandboxEvolution();
        auto proposals = sandbox.PendingProposals();
        const auto it = std::find_if(
            proposals.begin(), proposals.end(),
            [&](const auto& item) { return item.id == proposal_id; });
        if (it == proposals.end())
        {
            std::cerr << "sandbox proposal not found: " << proposal_id << '\n';
            host.Close();
            return 1;
        }

        const auto proposal = *it;
        if (proposal.status != sovereign::cognitive::SandboxProposalStatus::ValidationPassed)
        {
            if (!sandbox.ValidateProposal(proposal))
            {
                std::cerr << "sandbox validation failed for proposal " << proposal_id << '\n';
                host.Close();
                return 1;
            }

            sovereign::audit::AuditEntry validation;
            validation.category = "cognitive/evolution";
            validation.action = "sandbox_validation_passed";
            validation.subject = proposal_id;
            validation.detail = "validation passed during approval";
            static_cast<void>(host.Audit().Append(validation));
        }

        if (!sandbox.ApproveProposal(proposal_id, approver))
        {
            std::cerr << "sandbox approval failed for proposal " << proposal_id << '\n';
            host.Close();
            return 1;
        }

        sovereign::audit::AuditEntry e;
        e.category = "cognitive/evolution";
        e.action = "sandbox_proposal_approved";
        e.subject = proposal_id;
        e.detail = "approver=" + approver;
        static_cast<void>(host.Audit().Append(e));

        std::cout << "sandbox_approved proposal_id=" << proposal_id << " approver=" << approver << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "sandbox-apply")
    {
        if (argc < 3)
        {
            std::cerr << "usage: sovereign-cli sandbox-apply <proposal-id>\n";
            host.Close();
            return 1;
        }

        const std::string proposal_id = argv[2];
        auto sandbox = host.SandboxEvolution();
        if (!sandbox.ApplyApprovedProposal(proposal_id))
        {
            sovereign::audit::AuditEntry e;
            e.category = "cognitive/evolution";
            e.action = "sandbox_proposal_apply_failed";
            e.subject = proposal_id;
            e.detail = "apply failed or proposal was not approved";
            static_cast<void>(host.Audit().Append(e));
            std::cerr << "sandbox apply failed for proposal " << proposal_id << '\n';
            host.Close();
            return 1;
        }

        sovereign::audit::AuditEntry e;
        e.category = "cognitive/evolution";
        e.action = "sandbox_proposal_applied";
        e.subject = proposal_id;
        e.detail = "applied in isolated sandbox";
        static_cast<void>(host.Audit().Append(e));

        std::cout << "sandbox_applied proposal_id=" << proposal_id << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "sandbox-rollback")
    {
        if (argc < 4)
        {
            std::cerr << "usage: sovereign-cli sandbox-rollback <proposal-id> <reason>\n";
            host.Close();
            return 1;
        }

        const std::string proposal_id = argv[2];
        std::string reason;
        for (int i = 3; i < argc; ++i)
        {
            if (!reason.empty())
                reason += ' ';
            reason += argv[i];
        }

        auto sandbox = host.SandboxEvolution();
        if (!sandbox.RollbackProposal(proposal_id, reason))
        {
            std::cerr << "sandbox rollback failed for proposal " << proposal_id << '\n';
            host.Close();
            return 1;
        }

        sovereign::audit::AuditEntry e;
        e.category = "cognitive/evolution";
        e.action = "sandbox_proposal_rolled_back";
        e.subject = proposal_id;
        e.detail = reason;
        static_cast<void>(host.Audit().Append(e));

        std::cout << "sandbox_rolled_back proposal_id=" << proposal_id << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "sandbox-lifecycle")
    {
        auto status_name = [](sovereign::cognitive::SandboxProposalStatus status) {
            using sovereign::cognitive::SandboxProposalStatus;
            switch (status)
            {
            case SandboxProposalStatus::Draft: return "draft";
            case SandboxProposalStatus::Isolated: return "isolated";
            case SandboxProposalStatus::ValidationPending: return "validation-pending";
            case SandboxProposalStatus::ValidationPassed: return "validation-passed";
            case SandboxProposalStatus::AwaitingApproval: return "awaiting-approval";
            case SandboxProposalStatus::Approved: return "approved";
            case SandboxProposalStatus::Applied: return "applied";
            case SandboxProposalStatus::Rejected: return "rejected";
            case SandboxProposalStatus::RolledBack: return "rolled-back";
            }
            return "unknown";
        };

        auto sandbox = host.SandboxEvolution();
        const auto proposals = sandbox.PendingProposals();
        const auto records = sandbox.LifecycleRecords();
        std::cout << "sandbox_lifecycle proposals=" << proposals.size()
                  << " records=" << records.size() << '\n';
        for (const auto& proposal : proposals)
        {
            std::cout << "proposal_id=" << proposal.id
                      << " status=" << status_name(proposal.status)
                      << " title=" << proposal.title << '\n';
        }
        for (const auto& record : records)
        {
            const bool applied = record.summary.rfind("Applied proposal remains isolated;", 0) == 0;
            std::cout << "proposal_id=" << record.proposal_id
                      << " status=" << (applied ? "applied" : "rolled-back")
                      << " timestamp=" << record.unix_seconds
                      << " summary=" << record.summary << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "external-request" && argc >= 4)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto session = host.Identity().ValidateSession(sid);
        if (!session.Ok())
        {
            std::cerr << "session invalid; run login again\n";
            host.Close();
            return 1;
        }

        std::string action = argv[2];
        std::string summary;
        for (int i = 3; i < argc; ++i)
        {
            if (i > 3)
                summary.push_back(' ');
            summary += argv[i];
        }

        std::string decision_hex;
        if (!host.External().Request(session.value.principal_id, action, summary, "cli:external-request", decision_hex))
        {
            std::cerr << "external request failed\n";
            host.Close();
            return 1;
        }

        std::cout << "decision_hex=" << decision_hex << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "external-approve" && argc >= 4)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto session = host.Identity().ValidateSession(sid);
        if (!session.Ok())
        {
            std::cerr << "session invalid; run login again\n";
            host.Close();
            return 1;
        }

        std::string reason;
        for (int i = 3; i < argc; ++i)
        {
            if (i > 3)
                reason.push_back(' ');
            reason += argv[i];
        }

        if (!host.External().Approve(session.value.principal_id, argv[2], reason))
        {
            std::cerr << "external approval failed\n";
            host.Close();
            return 1;
        }

        std::cout << "external approved\n";
        host.Close();
        return 0;
    }

    if (cmd == "plan" && argc >= 3)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::PrincipalId actor{};
        // use session validation path via identity if available — store principal in session file?
        // Fallback: nil principal is ok for plan heuristics
        std::string goal;
        for (int i = 2; i < argc; ++i)
        {
            if (i > 2) goal.push_back(' ');
            goal += argv[i];
        }
        std::cout << "plan: building..." << std::endl;
        auto r = host.Cognitive().BuildPlan(actor, goal);
        if (!r.Ok())
        {
            std::cerr << "plan failed\n";
            host.Close();
            return 1;
        }
        std::cout << "goal=" << r.value.goal << std::endl;
        std::cout << "confidence=" << r.value.confidence << std::endl;
        std::cout << "enrichment=" << r.value.enrichment_status << std::endl;
        {
            sovereign::audit::AuditEntry e;
            e.category = "cognitive";
            e.action = "plan";
            e.detail = r.value.goal;
            e.subject = r.value.enrichment_status;
            static_cast<void>(host.Audit().Append(e));
        }
        std::cout << "uncertainty=" << r.value.uncertainty_notes << '\n';
        for (std::size_t i = 0; i < r.value.steps.size(); ++i)
        {
            const auto& st = r.value.steps[i];
            std::cout << "step" << i << " action=" << st.action
                      << " gov=" << (st.requires_governance ? "1" : "0")
                      << " detail=" << st.detail << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "audit-list")
    {
        if (argc >= 3)
        {
            auto r = host.Audit().ListByCategory(argv[2], 50);
            if (!r.Ok())
            {
                std::cerr << "audit-list failed\n";
                host.Close();
                return 1;
            }
            for (const auto& e : r.value)
            {
                std::cout << e.unix_seconds << ' ' << e.category << ' '
                          << e.action << ' ' << e.subject << ' ' << e.detail
                          << '\n';
            }
        }
        else
        {
            auto r = host.Audit().List(50);
            if (!r.Ok())
            {
                std::cerr << "audit-list failed\n";
                host.Close();
                return 1;
            }
            for (const auto& e : r.value)
            {
                std::cout << e.unix_seconds << ' ' << e.category << ' '
                          << e.action << ' ' << e.subject << ' ' << e.detail
                          << '\n';
            }
        }
        host.Close();
        return 0;
    }


    if (cmd == "loop" && argc >= 3)
    {
        // Governed cognitive loop: plan → recommend → [approve] → execute → reflect
        // Usage: sovereign-cli loop [--auto-approve] <goal...>
        bool auto_approve = false;
        int argi = 2;
        if (argi < argc && std::string(argv[argi]) == "--auto-approve")
        {
            auto_approve = true;
            ++argi;
        }
        if (argi >= argc)
        {
            std::cerr << "usage: sovereign-cli loop [--auto-approve] <goal...>\n";
            host.Close();
            return 1;
        }
        std::string goal;
        for (int i = argi; i < argc; ++i)
        {
            if (i > argi) goal.push_back(' ');
            goal += argv[i];
        }

        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto session = host.Identity().ValidateSession(sid);
        if (!session.Ok())
        {
            std::cerr << "session invalid; run login again\n";
            host.Close();
            return 1;
        }
        const sovereign::PrincipalId actor = session.value.principal_id;

        std::cout << "=== loop: plan ===\n";
        auto plan = host.Cognitive().BuildPlan(actor, goal);
        if (!plan.Ok())
        {
            std::cerr << "plan failed\n";
            host.Close();
            return 1;
        }
        std::cout << "confidence=" << plan.value.confidence << '\n';
        std::cout << "enrichment=" << plan.value.enrichment_status << '\n';
        for (std::size_t i = 0; i < plan.value.steps.size(); ++i)
            std::cout << "step" << i << " " << plan.value.steps[i].action
                      << " gov=" << (plan.value.steps[i].requires_governance ? 1 : 0)
                      << " " << plan.value.steps[i].detail << '\n';

        const std::string action = "mature";
        const std::string summary = goal;
        std::cout << "=== loop: recommend ===\n";
        auto rec = host.Cognitive().RecommendAction(actor, action, summary, "loop");
        if (!rec.Ok())
        {
            std::cerr << "recommend failed\n";
            host.Close();
            return 1;
        }
        const auto decision_hex = sovereign::ToHex(rec.value.governance_decision_id);
        std::cout << "governance_decision_id=" << decision_hex << '\n';

        if (!auto_approve)
        {
            std::cout << "=== loop: paused for human approval ===\n";
            std::cout << "next:\n  sovereign-cli approve " << decision_hex
                      << " \"approved via loop\"\n  sovereign-cli execute " << action
                      << " " << decision_hex << "\n";
            sovereign::audit::AuditEntry e;
            e.category = "cognitive";
            e.action = "loop_paused";
            e.actor = actor;
            e.subject = decision_hex;
            e.detail = goal;
            static_cast<void>(host.Audit().Append(e));
            host.Close();
            return 0;
        }

        std::cout << "=== loop: auto-approve ===\n";
        sovereign::governance::DecisionId did{};
        did.bytes = rec.value.governance_decision_id;
        auto ap = host.Governance().Approve(actor, true, did, "loop --auto-approve");
        if (!ap.Ok())
        {
            std::cerr << "approve failed error=" << static_cast<int>(ap.error) << '\n';
            host.Close();
            return 1;
        }
        std::cout << "approved\n";

        std::cout << "=== loop: execute ===\n";
        host.Executor().RegisterHandler(action, [](const std::string& a) {
            sovereign::executor::Result<std::string> r;
            r.value = std::string("loop-executed:") + a;
            return r;
        });
        auto ex = host.Executor().Execute(action, rec.value.governance_decision_id);
        if (!ex.Ok())
        {
            std::cerr << "execute failed error=" << static_cast<int>(ex.error) << '\n';
            host.Close();
            return 1;
        }
        std::cout << "executed ok detail=" << ex.value.detail << '\n';

        std::cout << "=== loop: reflect ===\n";
        auto ref = host.Cognitive().Reflect(
            actor, goal, std::string("completed loop action=") + action +
                             " detail=" + ex.value.detail);
        if (ref.Ok())
            std::cout << "reflection recorded\n";
        else
            std::cout << "reflection skipped\n";

        sovereign::audit::AuditEntry e;
        e.category = "cognitive";
        e.action = "loop_complete";
        e.actor = actor;
        e.subject = decision_hex;
        e.detail = goal;
        static_cast<void>(host.Audit().Append(e));
        host.Close();
        return 0;
    }

    if (cmd == "memory-delete")
    {
        const auto global_read = host.Gate().RequireForAction("memory_global_read");
        if (!global_read.allowed) {
            std::cerr << "capability_denied id=" << global_read.capability_id
                      << " reason=" << global_read.reason << "\n";
            host.Close(); return 3;
        }
        sovereign::memory::RecordId id;
        if (argc != 3 || !FromHex(argv[2], id.bytes))
        {
            std::cerr << "memory-delete failed\n";
            host.Close();
            return 1;
        }
        auto r = host.Memory().Delete(id);
        if (!r.Ok())
        {
            std::cerr << "memory-delete failed\n";
            host.Close();
            return 1;
        }
        std::cout << "memory_deleted=1\n";
        host.Close();
        return 0;
    }

    if (cmd == "memory-revoke-consent")
    {
        if (argc != 3)
        {
            std::cerr << "memory-revoke-consent failed\n";
            host.Close();
            return 1;
        }
        auto r = host.Memory().RevokeConsent(argv[2]);
        if (!r.Ok())
        {
            std::cerr << "memory-revoke-consent failed\n";
            host.Close();
            return 1;
        }
        std::cout << "revoked_count=" << r.value << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "memory-purge-deleted")
    {
        if (argc != 2)
        {
            std::cerr << "memory-purge-deleted failed\n";
            host.Close();
            return 1;
        }
        auto r = host.Memory().PurgeDeleted();
        if (!r.Ok())
        {
            std::cerr << "memory-purge-deleted failed\n";
            host.Close();
            return 1;
        }
        std::cout << "purged_count=" << r.value << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "recommend" && argc >= 4)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto session = host.Identity().ValidateSession(sid);
        if (!session.Ok())
        {
            std::cerr << "session invalid; run login again\n";
            host.Close();
            return 1;
        }
        sovereign::PrincipalId actor = session.value.principal_id;
        auto r = host.Cognitive().RecommendAction(
            actor, argv[2], argv[3], "cli");
        if (!r.Ok())
        {
            std::cerr << "recommend failed\n";
            host.Close();
            return 1;
        }
        std::cout << "governance_decision_id="
                  << ToHex(r.value.governance_decision_id) << '\n';
        host.Close();
        return 0;
    }


    if (cmd == "workspace-runtime-activation-request")
    {
        if (argc < 6)
        {
            std::cerr << "usage: sovereign-cli workspace-runtime-activation-request "
                      << "<provider-id> <key-id> <catalog-sha256> <summary...>\\n";
            host.Close();
            return 2;
        }

        sovereign::identity::Session requester_session{};
        std::string session_error;
        if (!LoadActiveSession(host, requester_session, false, session_error))
        {
            std::cerr << "activation_request_denied reason=" << session_error << '\n';
            host.Close();
            return 3;
        }
        const auto roles = host.Identity().GetRoles(requester_session.principal_id);
        if (!roles.Ok())
        {
            std::cerr << "activation_request_denied reason=role_lookup_failed\n";
            host.Close();
            return 3;
        }

        auto requester_role = sovereign::governance::GovernanceRole::Guest;
        for (const auto& role_name : roles.value)
        {
            const auto role = sovereign::governance::RoleFromString(role_name);
            if (sovereign::governance::AtLeast(role, sovereign::governance::GovernanceRole::Owner))
            {
                requester_role = sovereign::governance::GovernanceRole::Owner;
                break;
            }
            if (sovereign::governance::AtLeast(role, sovereign::governance::GovernanceRole::Administrator))
                requester_role = sovereign::governance::GovernanceRole::Administrator;
            else if (sovereign::governance::AtLeast(role, sovereign::governance::GovernanceRole::Operator) &&
                     !sovereign::governance::AtLeast(requester_role, sovereign::governance::GovernanceRole::Operator))
                requester_role = sovereign::governance::GovernanceRole::Operator;
        }

        std::string summary;
        for (int i = 5; i < argc; ++i)
        {
            if (!summary.empty()) summary.push_back(' ');
            summary += argv[i];
        }
        const auto request = host.RequestWorkspaceRuntimeProviderActivation(
            requester_session.principal_id, requester_role, argv[2], argv[3], argv[4], summary);
        if (!request.Ok())
        {
            std::cerr << "activation_request_failed error="
                      << static_cast<int>(request.error) << '\n';
            host.Close();
            return 1;
        }
        std::cout << "activation_request_pending decision_id="
                  << sovereign::ToHex(request.value.bytes)
                  << " owner_approval_required=1 activation_performed=0\n";
        host.Close();
        return 0;
    }

    if (cmd == "pending-decisions")
    {
        sovereign::identity::Session viewer_session{};
        std::string session_error;
        if (!LoadActiveSession(host, viewer_session, false, session_error))
        {
            std::cerr << "pending-decisions denied reason=" << session_error << '\n';
            host.Close();
            return 3;
        }
        auto r = host.Governance().ListPending();
        if (!r.Ok())
        {
            std::cerr << "pending-decisions failed\n";
            host.Close();
            return 1;
        }
        for (const auto& d : r.value)
        {
            std::cout << ToHex(d.id.bytes) << ' ' << d.action << ' '
                      << d.summary << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "archive-store" && argc >= 4)
    {
        sovereign::archive::Artifact a;
        a.label = argv[2];
        a.content_hash = argv[3];
        auto r = host.Archive().Store(a);
        if (!r.Ok())
        {
            std::cerr << "archive-store failed\n";
            host.Close();
            return 1;
        }
        std::cout << "artifact_id=" << ToHex(r.value.bytes) << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "sync-export" && argc >= 4)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        sovereign::PrincipalId actor{};
        if (LoadSession(cfg.data_root, session_bytes))
        {
            sovereign::identity::SessionId sid{};
            sid.bytes = session_bytes;
            auto session = host.Identity().ValidateSession(sid);
            if (session.Ok())
                actor = session.value.principal_id;
        }
        auto r = host.Sync().RecordExport(actor, argv[2], argv[3]);
        if (!r.Ok())
        {
            std::cerr << "sync-export failed\n";
            host.Close();
            return 1;
        }
        std::cout << "sync_id=" << ToHex(r.value.bytes) << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "approve" && argc >= 4)
    {
        sovereign::governance::DecisionId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad decision id\n";
            host.Close();
            return 1;
        }
        sovereign::identity::Session owner_session{};
        std::string session_error;
        if (!LoadActiveSession(host, owner_session, true, session_error))
        {
            std::cerr << "governance_denied reason=" << session_error << '\n';
            host.Close();
            return 3;
        }
        auto r = host.Governance().Approve(
            owner_session.principal_id, sovereign::governance::GovernanceRole::Owner,
            id, argv[3]);
        if (!r.Ok())
        {
            std::cerr << "approve failed\n";
            host.Close();
            return 1;
        }
        std::cout << "approved\n";
        {
            sovereign::audit::AuditEntry e;
            e.category = "governance";
            e.action = "approve";
            e.subject = argv[2];
            e.detail = argv[3];
            static_cast<void>(host.Audit().Append(e));
            // Evidence pack: durable archive + memory + semantic
            sovereign::archive::Artifact a;
            a.label = std::string("governance-approve-") + argv[2];
            a.content_hash = argv[2];
            auto art = host.Archive().Store(a);
            if (art.Ok())
                std::cout << "evidence_artifact=" << ToHex(art.value.bytes)
                          << '\n';
            sovereign::memory::MemoryRecord rec;
            rec.tags = {"governance", "approve", "evidence"};
            rec.metadata.workspace = "governance";
            rec.body = std::string("approved ") + argv[2] + " reason=" + argv[3];
            static_cast<void>(host.Memory().Append(rec));
            static_cast<void>(host.Semantic().Upsert(rec.body, rec.tags, rec.metadata.workspace));
        }
        host.Close();
        return 0;
    }

    if ((cmd == "reject" || cmd == "deny") && argc >= 4)
    {
        sovereign::governance::DecisionId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad decision id\n";
            host.Close();
            return 1;
        }
        sovereign::identity::Session owner_session{};
        std::string session_error;
        if (!LoadActiveSession(host, owner_session, true, session_error))
        {
            std::cerr << "governance_denied reason=" << session_error << '\n';
            host.Close();
            return 3;
        }
        auto r = host.Governance().Reject(
            owner_session.principal_id, sovereign::governance::GovernanceRole::Owner,
            id, argv[3]);
        if (!r.Ok())
        {
            std::cerr << "reject failed\n";
            host.Close();
            return 1;
        }
        std::cout << "rejected\n";
        {
            sovereign::audit::AuditEntry e;
            e.category = "governance";
            e.action = "reject";
            e.subject = argv[2];
            e.detail = argv[3];
            static_cast<void>(host.Audit().Append(e));
        }
        host.Close();
        return 0;
    }

    if (cmd == "override" && argc >= 4)
    {
        sovereign::governance::DecisionId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad decision id\n";
            host.Close();
            return 1;
        }
        sovereign::identity::Session owner_session{};
        std::string session_error;
        if (!LoadActiveSession(host, owner_session, true, session_error))
        {
            std::cerr << "governance_denied reason=" << session_error << '\n';
            host.Close();
            return 3;
        }
        auto r = host.Governance().Override(
            owner_session.principal_id, sovereign::governance::GovernanceRole::Owner,
            id, argv[3]);
        if (!r.Ok())
        {
            std::cerr << "override failed\n";
            host.Close();
            return 1;
        }
        std::cout << "overridden\n";
        {
            sovereign::audit::AuditEntry e;
            e.category = "governance";
            e.action = "override";
            e.subject = argv[2];
            e.detail = argv[3];
            static_cast<void>(host.Audit().Append(e));
        }
        host.Close();
        return 0;
    }

    if (cmd == "rule-set" && argc >= 5)
    {
        sovereign::identity::Session owner_session{};
        std::string session_error;
        if (!LoadActiveSession(host, owner_session, true, session_error))
        {
            std::cerr << "governance_denied reason=" << session_error << '\n';
            host.Close();
            return 3;
        }
        sovereign::governance::GovernanceRule rule;
        rule.action = argv[2];
        rule.allow_auto_approval = std::string(argv[3]) == "1";
        rule.minimum_auto_approve_role =
            sovereign::governance::RoleFromString(argv[4]);
        rule.minimum_approval_authority_role =
            sovereign::governance::RoleFromString(argv[4]);
        host.Governance().SetRule(rule);
        std::cout << "rule_set action=" << rule.action << '\n';
        host.Close();
        return 0;
    }




    if (cmd == "mfa-enroll-begin")
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto r = host.Identity().BeginTotpEnrollment(sid);
        if (!r.Ok())
        {
            std::cerr << "mfa-enroll-begin failed error="
                      << static_cast<int>(r.error) << '\n';
            host.Close();
            return 1;
        }
        std::cout << "otpauth_uri=" << r.value << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "mfa-enroll-confirm" && argc >= 3)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto r = host.Identity().ConfirmTotpEnrollment(sid, argv[2]);
        if (!r.Ok())
        {
            PrintIdentityFailure("mfa-enroll-confirm", r);
            host.Close();
            return 1;
        }
        std::cout << "totp_enrolled=1\n";
        host.Close();
        return 0;
    }


    if (cmd == "mfa-recovery-generate")
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto r = host.Identity().GenerateRecoveryCodes(sid);
        if (!r.Ok())
        {
            PrintIdentityFailure("mfa-recovery-generate", r);
            host.Close();
            return 1;
        }
        for (const auto& c : r.value)
            std::cout << "recovery_code=" << c << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "mfa-status")
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto session = host.Identity().ValidateSession(sid);
        if (!session.Ok())
        {
            std::cerr << "session invalid\n";
            host.Close();
            return 1;
        }
        auto st = host.Identity().GetMfaStatus(session.value.principal_id);
        if (!st.Ok())
        {
            std::cerr << "mfa-status failed\n";
            host.Close();
            return 1;
        }
        std::cout << "totp_enrolled=" << (st.value.totp_enrolled ? "1" : "0")
                  << " step_up_execute="
                  << (st.value.step_up_required_for_execute ? "1" : "0")
                  << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "session-revoke")
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto r = host.Identity().RevokeSession(sid);
        if (!r.Ok())
        {
            PrintIdentityFailure("session-revoke", r);
            host.Close();
            return 1;
        }
        // clear local session file
        std::error_code ec;
        std::filesystem::remove(SessionFilePath(cfg.data_root), ec);
        sovereign::audit::AuditEntry e;
        e.category = "identity";
        e.action = "session_revoke";
        e.detail = "self-revoke via cli";
        static_cast<void>(host.Audit().Append(e));
        std::cout << "session_revoked\n";
        host.Close();
        return 0;
    }

    if (cmd == "principal-suspend" && argc >= 3)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        sovereign::PrincipalId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad principal id\n";
            host.Close();
            return 1;
        }
        auto r = host.Identity().SetPrincipalStatus(
            sid, id, sovereign::identity::PrincipalStatus::Suspended);
        if (!r.Ok())
        {
            PrintIdentityFailure("principal-suspend", r);
            host.Close();
            return 1;
        }
        sovereign::audit::AuditEntry e;
        e.category = "identity";
        e.action = "principal_suspend";
        e.subject = argv[2];
        e.detail = "suspended via cli";
        static_cast<void>(host.Audit().Append(e));
        std::cout << "principal_suspended id=" << argv[2] << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "principal-revoke" && argc >= 3)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        sovereign::PrincipalId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad principal id\n";
            host.Close();
            return 1;
        }
        auto r = host.Identity().SetPrincipalStatus(
            sid, id, sovereign::identity::PrincipalStatus::Revoked);
        if (!r.Ok())
        {
            PrintIdentityFailure("principal-revoke", r);
            host.Close();
            return 1;
        }
        sovereign::audit::AuditEntry e;
        e.category = "identity";
        e.action = "principal_revoke";
        e.subject = argv[2];
        e.detail = "revoked via cli";
        static_cast<void>(host.Audit().Append(e));
        std::cout << "principal_revoked id=" << argv[2] << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "logout")
    {
        std::array<std::uint8_t, 16> session_bytes{};
        bool have_session = false;
        const char* session_override = std::getenv("SOVEREIGN_ACTIVE_SESSION_ID");
        if (session_override != nullptr && session_override[0] != '\0')
            have_session = sovereign::FromHex(session_override, session_bytes);
        else
            have_session = LoadSession(cfg.data_root, session_bytes);
        if (have_session)
        {
            sovereign::identity::SessionId sid{};
            sid.bytes = session_bytes;
            static_cast<void>(host.Identity().RevokeSession(sid));
            std::array<std::uint8_t, 16> stored_session{};
            if (LoadSession(cfg.data_root, stored_session) && stored_session == session_bytes)
            {
                std::error_code ec;
                std::filesystem::remove(SessionFilePath(cfg.data_root), ec);
            }
        }
        {
            sovereign::audit::AuditEntry e;
            e.category = "identity";
            e.action = "logout";
            e.detail = "cli logout";
            static_cast<void>(host.Audit().Append(e));
        }
        std::cout << "logged_out\n";
        host.Close();
        return 0;
    }

    auto create_operator = [&](const std::string& secret) -> int
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto r = host.Identity().CreateOperator(sid, argv[2], secret);
        if (!r.Ok())
        {
            PrintIdentityFailure("operator-create", r);
            host.Close();
            return 1;
        }
        std::cout << "operator_id=" << ToHex(r.value.bytes) << '\n';
        host.Close();
        return 0;
    };

    if (cmd == "operator-create" && argc == 3)
    {
        auto secret = ReadHiddenInput("New operator password: ");
        if (secret.empty())
        {
            std::cerr << "operator-create failed: password_input_required\n";
            host.Close();
            return 2;
        }
        return create_operator(secret.value);
    }

    if (cmd == "operator-create-stdin" && argc == 3)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        RecoveryPassphrase secret;
        if (!std::getline(std::cin, secret.value) || secret.empty())
        {
            std::cerr << "operator-create failed: password_input_required\n";
            host.Close();
            return 2;
        }
        return create_operator(secret.value);
    }

    if (cmd == "operator-create" && argc >= 4)
    {
        std::cerr << "operator-create rejected: password_on_command_line_forbidden; use operator-create <name> or operator-create-stdin <name>\n";
        host.Close();
        return 2;
    }


    if (cmd == "service-create" && argc >= 3)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto r = host.Identity().CreateServicePrincipal(sid, argv[2]);
        if (!r.Ok())
        {
            PrintIdentityFailure("service-create", r);
            host.Close();
            return 1;
        }
        std::cout << "service_id=" << ToHex(r.value.bytes) << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "machine-create" && argc >= 3)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto r = host.Identity().CreateMachinePrincipal(sid, argv[2]);
        if (!r.Ok())
        {
            PrintIdentityFailure("machine-create", r);
            host.Close();
            return 1;
        }
        std::cout << "machine_id=" << ToHex(r.value.bytes) << '\n';
        host.Close();
        return 0;
    }

    if ((cmd == "role-add" || cmd == "role-grant") && argc >= 4)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        sovereign::PrincipalId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad principal id\n";
            host.Close();
            return 1;
        }

        const auto principal = host.Identity().GetPrincipal(id);
        if (!principal.Ok())
        {
            std::cerr << "role-add failed: "
                      << sovereign::identity::IdentityErrorToString(principal.error)
                      << '\n';
            host.Close();
            return 1;
        }

        auto r = host.Identity().AssignRole(sid, id, argv[3]);
        if (!r.Ok())
        {
            std::cerr << "role-add failed: "
                      << sovereign::identity::IdentityErrorToString(r.error)
                      << '\n';
            host.Close();
            return 1;
        }
        sovereign::audit::AuditEntry e;
        e.category = "identity";
        e.action = "role_add";
        e.subject = argv[2];
        e.detail = std::string("assigned role ") + argv[3];
        static_cast<void>(host.Audit().Append(e));
        std::cout << "role_added id=" << argv[2] << " role=" << argv[3] << '\n';
        host.Close();
        return 0;
    }

    if ((cmd == "role-remove" || cmd == "role-revoke") && argc >= 4)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        sovereign::PrincipalId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad principal id\n";
            host.Close();
            return 1;
        }

        const auto principal = host.Identity().GetPrincipal(id);
        if (!principal.Ok())
        {
            std::cerr << "role-remove failed: "
                      << sovereign::identity::IdentityErrorToString(principal.error)
                      << '\n';
            host.Close();
            return 1;
        }

        auto r = host.Identity().RevokeRole(sid, id, argv[3]);
        if (!r.Ok())
        {
            std::cerr << "role-remove failed: "
                      << sovereign::identity::IdentityErrorToString(r.error)
                      << '\n';
            host.Close();
            return 1;
        }
        sovereign::audit::AuditEntry e;
        e.category = "identity";
        e.action = "role_remove";
        e.subject = argv[2];
        e.detail = std::string("revoked role ") + argv[3];
        static_cast<void>(host.Audit().Append(e));
        std::cout << "role_removed id=" << argv[2] << " role=" << argv[3] << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "roles" && argc >= 3)
    {
        sovereign::PrincipalId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad principal id\n";
            host.Close();
            return 1;
        }

        const auto principal = host.Identity().GetPrincipal(id);
        if (!principal.Ok())
        {
            std::cerr << "roles failed: "
                      << sovereign::identity::IdentityErrorToString(principal.error)
                      << '\n';
            host.Close();
            return 1;
        }

        auto r = host.Identity().GetRoles(id);
        if (!r.Ok())
        {
            std::cerr << "roles failed: "
                      << sovereign::identity::IdentityErrorToString(r.error)
                      << '\n';
            host.Close();
            return 1;
        }
        for (const auto& role : r.value)
            std::cout << role << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "decision-get" && argc >= 3)
    {
        sovereign::governance::DecisionId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad decision id\n";
            host.Close();
            return 1;
        }
        auto r = host.Governance().Get(id);
        if (!r.Ok())
        {
            std::cerr << "decision-get failed\n";
            host.Close();
            return 1;
        }
        const auto& d = r.value;
        std::cout << "id=" << ToHex(d.id.bytes) << '\n';
        std::cout << "action=" << d.action << '\n';
        std::cout << "summary=" << d.summary << '\n';
        std::cout << "status=" << static_cast<int>(d.status) << '\n';
        std::cout << "evidence=" << d.evidence_ref << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "change-credential" && argc >= 4)
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto r = host.Identity().ChangeCredential(sid, argv[2], argv[3]);
        if (!r.Ok())
        {
            PrintIdentityFailure("change-credential", r);
            host.Close();
            return 1;
        }
        std::cout << "credential_changed\n";
        {
            sovereign::audit::AuditEntry e;
            e.category = "identity";
            e.action = "change_credential";
            e.detail = "credential rotated";
            static_cast<void>(host.Audit().Append(e));
        }
        host.Close();
        return 0;
    }

    if (cmd == "principals")
    {
        std::array<std::uint8_t, 16> session_bytes{};
        if (!LoadSession(cfg.data_root, session_bytes))
        {
            std::cerr << "no session; run login first\n";
            host.Close();
            return 1;
        }
        sovereign::identity::SessionId sid{};
        sid.bytes = session_bytes;
        auto r = host.Identity().ListPrincipals(sid);
        if (!r.Ok())
        {
            PrintIdentityFailure("principals", r);
            host.Close();
            return 1;
        }
        for (const auto& pr : r.value)
        {
            std::cout << ToHex(pr.id.bytes) << ' ' << pr.display_name << ' '
                      << static_cast<int>(pr.kind) << ' '
                      << static_cast<int>(pr.status) << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "model-bind" && argc >= 4)
    {
        const std::string scope = argv[2];
        const std::string model = argv[3];
        host.Models().BindRoute(scope, model);
        sovereign::memory::MemoryRecord rec;
        rec.tags = {"model-route", scope};
        rec.body = "scope=" + scope + " model=" + model;
        rec.metadata.workspace = scope;
        (void)host.Memory().Append(rec);
        sovereign::audit::AuditEntry ae;
        ae.category = "model_router";
        ae.action = "model.bind";
        ae.subject = scope;
        ae.detail = "model=" + model;
        (void)host.Audit().Append(ae);
        std::cout << "bound scope=" << scope << " model=" << model << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "model-route" && argc >= 3)
    {
        const bool json = (std::string(argv[2]) == "--json");
        const std::string scope = json ? (argc >= 4 ? argv[3] : "") : argv[2];
        const auto recs = host.Memory().Search("scope=" + scope + " model=", scope);
        if (recs.Ok())
        {
            for (const auto& r : recs.value)
            {
                const auto pos = r.body.find(" model=");
                if (r.body.rfind("scope=" + scope + " ", 0) == 0 && pos != std::string::npos)
                    host.Models().BindRoute(scope, r.body.substr(pos + 7));
            }
        }
        const std::string resolved = host.Models().ResolveModel(scope, host.DefaultModel());
        if (json)
            std::cout << "{\"scope\":\"" << scope << "\",\"model\":\"" << resolved << "\",\"authority\":\"sovereign_policy_plane\"}\n";
        else
            std::cout << "scope=" << scope << " model=" << resolved << " authority=sovereign_policy_plane\n";
        host.Close();
        return 0;
    }

    if (cmd == "models")
    {
        auto r = host.Models().ListModels();
        if (!r.Ok())
        {
            std::cerr << "models unavailable (is ollama running?)\n";
            host.Close();
            return 1;
        }
        for (const auto& m : r.value)
        {
            std::cout << m.name << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "code-assist" && argc >= 3)
    {
        std::vector<std::string> files;
        std::string prompt;
        bool saw_dd = false;
        bool json_out = false;
        bool save = false;
        for (int i = 2; i < argc; ++i)
        {
            const std::string a = argv[i];
            if (!saw_dd && a == "--")
            {
                saw_dd = true;
                continue;
            }
            if (!saw_dd && a == "--json")
            {
                json_out = true;
                continue;
            }
            if (!saw_dd && a == "--save")
            {
                save = true;
                continue;
            }
            if (!saw_dd && a == "--file" && i + 1 < argc)
            {
                files.push_back(argv[++i]);
                continue;
            }
            if (!saw_dd && a.rfind("--file=", 0) == 0)
            {
                files.push_back(a.substr(7));
                continue;
            }
            if (!prompt.empty())
                prompt.push_back(' ');
            prompt += a;
        }
        if (prompt.empty())
        {
            std::cerr << "code-assist requires a prompt\n";
            host.Close();
            return 2;
        }

        std::ostringstream user;
        user << prompt;
        constexpr std::size_t kMaxFileBytes = 32 * 1024;
        for (const auto& path : files)
        {
            std::ifstream in(path);
            if (!in)
            {
                user << "\n\n[file missing: " << path << "]";
                continue;
            }
            std::string body;
            char buf[4096];
            while (in && body.size() < kMaxFileBytes)
            {
                in.read(buf, sizeof(buf));
                body.append(buf, static_cast<std::size_t>(in.gcount()));
            }
            if (body.size() >= kMaxFileBytes)
                body += "\n...[truncated]";
            user << "\n\n----- FILE: " << path << " -----\n" << body;
        }

        sovereign::model_router::ChatRequest req;
        req.model = host.DefaultModel();
        if (req.model.empty())
        {
            std::cerr << "No Owner-approved local model is configured. Set SOVEREIGN_OLLAMA_MODEL to an installed model tag after review.\n";
            host.Close();
            return 2;
        }
        std::string system =
            "You are Sovereign code-assist using the Owner-configured local model. "
            "Answer concisely. No system changes. Cite file paths when relevant.";
        if (json_out)
        {
            system +=
                " Respond with a single JSON object only, keys: "
                "summary (string), findings (array of strings), "
                "suggested_fixes (array of strings). No markdown.";
        }
        req.messages.push_back(sovereign::model_router::ChatMessage{
            "system", system, {}, {}});
        req.messages.push_back(sovereign::model_router::ChatMessage{
            "user", user.str(), {}, {}});
        auto r = host.Models().Chat(req);
        if (!r.Ok() || !r.value.ok)
        {
            std::cerr << "code-assist failed\n";
            host.Close();
            return 1;
        }
        std::cout << r.value.content << '\n';
        if (save)
        {
            sovereign::memory::MemoryRecord rec;
            rec.tags = {"code-assist"};
            rec.body = r.value.content;
            auto app = host.Memory().Append(rec);
            if (app.Ok())
                std::cout << "saved_record_id=" << ToHex(app.value.bytes) << '\n';
        }
        host.Close();
        return 0;
    }

    if ((cmd == "chat" || cmd == "chat-tools") && argc >= 3)
    {
        const bool ephemeral_chat = cmd == "chat-tools" && argc >= 3 &&
            std::string(argv[2]) == "--ephemeral";
        const int prompt_start = ephemeral_chat ? 3 : 2;
        if (prompt_start >= argc) {
            std::cerr << "usage: chat-tools [--ephemeral] <prompt>\n";
            host.Close();
            return 2;
        }
        std::string prompt;
        for (int i = prompt_start; i < argc; ++i)
        {
            if (i > prompt_start)
                prompt.push_back(' ');
            prompt += argv[i];
        }
        sovereign::model_router::ChatRequest req;
        req.model = host.DefaultModel();
        if (req.model.empty())
        {
            std::cerr << "No Owner-approved local model is configured. Set SOVEREIGN_OLLAMA_MODEL to an installed model tag after review.\n";
            host.Close();
            return 2;
        }
        req.messages.push_back(
            sovereign::model_router::ChatMessage{"user", prompt, {}, {}});
        if (cmd == "chat-tools") {
            const std::string system_prompt = ephemeral_chat
                ? "Use Sovereign tools before answering. This is an ephemeral voice session: do not persist user content or attempt long-term memory writes."
                : "Use Sovereign tools before answering.";
            req.messages.insert(req.messages.begin(), {"system", system_prompt, {}, {}});
            for (auto [n, d] : std::vector<std::pair<std::string,std::string>>{{"list_tools","List tools"},{"system_status","Host status"},{"doctor_check","Doctor check"},{"inventory_check","Inventory count"},{"purpose_list","Purpose packs"}})
                req.tools.push_back({n, d, "{\"type\":\"object\",\"properties\":{}}"});
        }
        auto run_t = [&](const std::string& n, const std::string& ag) -> std::string {
            sovereign::audit::AuditEntry ae; ae.category="chat_tool"; ae.action="tool."+n; ae.subject="chat-tools";
            ae.detail = "argument_bytes=" + std::to_string(ag.size());
            (void)host.Audit().Append(ae);
            if (n=="list_tools") return ephemeral_chat
                ? "tools=list_tools,system_status,doctor_check,inventory_check,purpose_list"
                : "tools=list_tools,system_status,doctor_check,inventory_check,purpose_list";
            if (n=="system_status") return "sovereign_os=2.0 caps="+std::to_string(host.Capabilities().List().value.size())+" nodes="+std::to_string(host.Nodes().List().value.size());
            if (n=="doctor_check") { auto r=sovereign::diagnostics::TransparencyService(host).RunDoctor(false); return "doctor_all_ok="+std::string(r.all_ok?"true":"false"); }
            if (n=="inventory_check") return "inventory="+std::to_string(host.Policy().ListInventoryAllowlist().size());
            if (n=="purpose_list") return "purposes="+std::to_string(host.Purpose().BuiltinPacks().size());
            if (n=="record_memory") return "memory_write_denied_requires_explicit_owner_save";
            return "unknown:"+n;
        };
        std::size_t turns = 0;
        for (int t = 0; t < 4; ++t) {
            auto r = host.Models().Chat(req);
            if (!r.Ok() || !r.value.ok) { std::cerr << "chat failed error=" << static_cast<int>(r.error) << " detail=" << r.value.error << '\n'; host.Close(); return 1; }
            auto calls = r.value.tool_calls;
            if (calls.empty() && cmd == "chat-tools") {
                auto pos = r.value.content.find("\"name\"");
                auto q1 = (pos!=std::string::npos) ? r.value.content.find('"', pos+6) : std::string::npos;
                auto q2 = (q1!=std::string::npos) ? r.value.content.find('"', q1+1) : std::string::npos;
                if (q1!=std::string::npos && q2!=std::string::npos && q2>q1+1) calls.push_back({"in_"+std::to_string(t), r.value.content.substr(q1+1, q2-q1-1), "{}"});
            }
            if (calls.empty() || cmd != "chat-tools" || t == 3) { std::cout << "model=" << r.value.model << "\ntool_calls_executed=" << turns << "\ncontent=" << r.value.content << '\n'; break; }
            if (t == 2) { req.tools.clear(); req.messages.push_back({"system", "Now provide a concise, plain-English final answer summarizing the tool results above. Do not output JSON.", {}, {}}); }
            sovereign::model_router::ChatMessage assistant_message{
                "assistant", r.value.content, {}, {}};
            assistant_message.tool_calls = calls;
            req.messages.push_back(std::move(assistant_message));
            for (const auto& tc : calls) { ++turns; auto res = run_t(tc.name, tc.arguments_json); std::cout << "tool_call name=" << tc.name << " result=" << res << '\n'; req.messages.push_back({"tool", res, tc.name, tc.id}); }
        }
        host.Close();
        return 0;
    }

    if (cmd == "execute" && argc >= 4)
    {
        {
            sovereign::capability::CapabilityRegistry _caps;
            if (_caps.Open(host.DataRoot()) == sovereign::capability::CapabilityError::Ok) {
                (void)_caps.SeedDefaults();
                sovereign::capability::CapabilityGate _gate(_caps);
                auto _d = _gate.RequireForAction("execute");
                if (!_d.allowed) {
                    std::cerr << "capability_denied id=" << _d.capability_id
                              << " reason=" << _d.reason << "\n";
                    host.Close();
                    return 3;
                }
            }
        }

        std::array<std::uint8_t, 16> decision{};
        if (!FromHex(argv[3], decision))
        {
            std::cerr << "bad decision id\n";
            host.Close();
            return 1;
        }
        std::string mfa_code;
        for (int i = 4; i + 1 < argc; ++i)
        {
            if (std::string(argv[i]) == "--mfa")
                mfa_code = argv[i + 1];
        }
        // Step-up when MFA enrolled
        {
            std::array<std::uint8_t, 16> session_bytes{};
            if (LoadSession(cfg.data_root, session_bytes))
            {
                sovereign::identity::SessionId sid{};
                sid.bytes = session_bytes;
                auto session = host.Identity().ValidateSession(sid);
                if (session.Ok())
                {
                    auto st = host.Identity().GetMfaStatus(session.value.principal_id);
                    if (st.Ok() && st.value.step_up_required_for_execute)
                    {
                        if (mfa_code.empty())
                        {
                            std::cerr << "mfa_required: pass --mfa <totp-or-recovery>\n";
                            host.Close();
                            return 1;
                        }
                        auto su = host.Identity().VerifyStepUp(sid, mfa_code);
                        if (!su.Ok())
                        {
                            std::cerr << "mfa_step_up_failed error="
                                      << static_cast<int>(su.error) << '\n';
                            host.Close();
                            return 1;
                        }
                    }
                }
            }
        }
        host.Executor().RegisterHandler(argv[2], [](const std::string& action) {
            sovereign::executor::Result<std::string> r;
            r.value = std::string("executed:") + action;
            return r;
        });
        auto r = host.Executor().Execute(argv[2], decision);
        if (!r.Ok())
        {
            std::cerr << "execute failed error=" << static_cast<int>(r.error)
                      << '\n';
            host.Close();
            return 1;
        }
        std::cout << "executed ok detail=" << r.value.detail << '\n';
        {
            sovereign::audit::AuditEntry e;
            e.category = "executor";
            e.action = "execute";
            e.subject = argv[3];
            e.detail = std::string(argv[2]) + " " + r.value.detail;
            static_cast<void>(host.Audit().Append(e));
        }
        host.Close();
        return 0;
    }


    if (cmd == "project-summary")
    {
        bool save = false;
        std::filesystem::path root = std::filesystem::current_path();
        for (int i = 2; i < argc; ++i)
        {
            if (std::string(argv[i]) == "--save")
                save = true;
            else
                root = argv[i];
        }
        std::vector<std::string> paths;
        const char* exts[] = {".hpp", ".h", ".cpp", ".cc", ".c", ".md", ".py", ".rs", ".go", ".ts", ".js"};
        std::error_code ec;
        if (std::filesystem::is_directory(root, ec))
        {
            for (auto it = std::filesystem::recursive_directory_iterator(
                     root,
                     std::filesystem::directory_options::skip_permission_denied,
                     ec);
                 it != std::filesystem::recursive_directory_iterator();
                 it.increment(ec))
            {
                if (ec)
                {
                    ec.clear();
                    continue;
                }
                if (!it->is_regular_file())
                    continue;
                const auto pth = it->path();
                const auto name = pth.filename().string();
                if (name == "CMakeLists.txt" || name.ends_with(".cmake"))
                {
                    paths.push_back(pth.string());
                }
                else
                {
                    const auto ext = pth.extension().string();
                    for (const char* e : exts)
                    {
                        if (ext == e)
                        {
                            paths.push_back(pth.string());
                            break;
                        }
                    }
                }
                if (paths.size() >= 40)
                    break;
            }
        }
        std::ostringstream user;
        user << "Summarize this project structure and main responsibilities.\n";
        user << "Root: " << root.string() << "\nFiles included: " << paths.size() << "\n";
        constexpr std::size_t kMaxTotal = 48 * 1024;
        std::size_t total = 0;
        for (const auto& path : paths)
        {
            if (total >= kMaxTotal)
                break;
            std::ifstream in(path);
            if (!in)
                continue;
            std::string body;
            char buf[4096];
            while (in && body.size() < 4096)
            {
                in.read(buf, sizeof(buf));
                body.append(buf, static_cast<std::size_t>(in.gcount()));
            }
            user << "\n----- " << path << " -----\n" << body;
            total += body.size();
        }
        sovereign::model_router::ChatRequest req;
        req.model = host.DefaultModel();
        if (req.model.empty())
        {
            std::cerr << "No Owner-approved local model is configured. Set SOVEREIGN_OLLAMA_MODEL to an installed model tag after review.\n";
            host.Close();
            return 2;
        }
        req.messages.push_back(sovereign::model_router::ChatMessage{
            "system",
            "You are Sovereign project analyst. Produce a concise architecture summary. "
            "No system changes.",
            {},
            {}});
        req.messages.push_back(
            sovereign::model_router::ChatMessage{"user", user.str(), {}, {}});
        auto r = host.Models().Chat(req);
        if (!r.Ok() || !r.value.ok)
        {
            std::cerr << "project-summary failed (is Ollama up? model="
                      << host.DefaultModel() << ")\n";
            host.Close();
            return 1;
        }
        std::cout << r.value.content << '\n';
        if (save)
        {
            sovereign::memory::MemoryRecord rec;
            rec.tags = {"project-summary"};
            rec.body = r.value.content;
            auto app = host.Memory().Append(rec);
            if (app.Ok())
                std::cout << "saved_record_id=" << ToHex(app.value.bytes) << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "review-diff" && argc >= 3)
    {
        bool save = false;
        std::string path;
        for (int i = 2; i < argc; ++i)
        {
            if (std::string(argv[i]) == "--save")
                save = true;
            else
                path = argv[i];
        }
        if (path.empty())
        {
            std::cerr << "review-diff requires a file\n";
            host.Close();
            return 2;
        }
        std::ifstream in(path);
        if (!in)
        {
            std::cerr << "cannot read diff file\n";
            host.Close();
            return 1;
        }
        std::string body;
        char buf[4096];
        while (in && body.size() < 64 * 1024)
        {
            in.read(buf, sizeof(buf));
            body.append(buf, static_cast<std::size_t>(in.gcount()));
        }
        sovereign::model_router::ChatRequest req;
        req.model = host.DefaultModel();
        if (req.model.empty())
        {
            std::cerr << "No Owner-approved local model is configured. Set SOVEREIGN_OLLAMA_MODEL to an installed model tag after review.\n";
            host.Close();
            return 2;
        }
        req.messages.push_back(sovereign::model_router::ChatMessage{
            "system",
            "You are a careful code reviewer. Identify bugs, risks, and missing tests. "
            "Be concise. No system changes.",
            {},
            {}});
        req.messages.push_back(sovereign::model_router::ChatMessage{
            "user",
            std::string("Review this unified diff:\n") + body,
            {},
            {}});
        auto r = host.Models().Chat(req);
        if (!r.Ok() || !r.value.ok)
        {
            std::cerr << "review-diff failed (Ollama up? model="
                      << host.DefaultModel() << ")\n";
            host.Close();
            return 1;
        }
        std::cout << r.value.content << '\n';
        if (save)
        {
            sovereign::memory::MemoryRecord rec;
            rec.tags = {"review-diff"};
            rec.body = r.value.content;
            auto app = host.Memory().Append(rec);
            if (app.Ok())
                std::cout << "saved_record_id=" << ToHex(app.value.bytes) << '\n';
        }
        host.Close();
        return 0;
    }


    if (cmd == "brief")
    {
        auto b = host.Briefing().Build();
        std::cout << b.rendered_text;
        host.Close();
        return 0;
    }

    if (cmd == "goal-add" && argc >= 4)
    {
        sovereign::goals::Goal g;
        g.priority = std::atoi(argv[2]);
        std::string title;
        for (int i = 3; i < argc; ++i)
        {
            if (i > 3)
                title.push_back(' ');
            title += argv[i];
        }
        g.title = title;
        std::array<std::uint8_t, 16> session_bytes{};
        if (LoadSession(cfg.data_root, session_bytes))
        {
            sovereign::identity::SessionId sid{};
            sid.bytes = session_bytes;
            auto session = host.Identity().ValidateSession(sid);
            if (session.Ok())
                g.owner = session.value.principal_id;
        }
        auto r = host.Goals().Create(g);
        if (!r.Ok())
        {
            std::cerr << "goal-add failed\n";
            host.Close();
            return 1;
        }
        std::cout << "goal_id=";
        // print hex
        static constexpr char k[] = "0123456789abcdef";
        for (auto b : r.value.bytes)
        {
            std::cout << k[(b >> 4) & 0xF] << k[b & 0xF];
        }
        std::cout << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "goal-list")
    {
        auto r = host.Goals().ListAll();
        if (!r.Ok())
        {
            host.Close();
            return 1;
        }
        for (const auto& g : r.value)
        {
            static constexpr char k[] = "0123456789abcdef";
            for (auto b : g.id.bytes)
                std::cout << k[(b >> 4) & 0xF] << k[b & 0xF];
            std::cout << ' ' << g.priority << ' '
                      << static_cast<int>(g.status) << ' ' << g.title << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "goal-complete" && argc >= 3)
    {
        sovereign::goals::GoalId id{};
        if (!FromHex(argv[2], id.bytes))
        {
            std::cerr << "bad goal id\n";
            host.Close();
            return 1;
        }
        auto r = host.Goals().SetStatus(id, sovereign::goals::GoalStatus::Completed);
        if (!r.Ok())
        {
            std::cerr << "goal-complete failed\n";
            host.Close();
            return 1;
        }
        std::cout << "completed\n";
        host.Close();
        return 0;
    }


    if (cmd == "memory-search" && argc >= 4)
    {
        const std::string workspace = argv[2];
        std::string q;
        for (int i = 3; i < argc; ++i)
        {
            if (i > 3)
                q.push_back(' ');
            q += argv[i];
        }
        auto r = host.Memory().Search(q, workspace);
        if (!r.Ok())
        {
            std::cerr << "memory-search failed\n";
            host.Close();
            return 1;
        }
        for (const auto& rec : r.value)
            std::cout << rec.body << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "workspace-init-domains")
    {
        const char* domains[][2] = {
            {"development", "development"},
            {"knowledge", "knowledge"},
            {"business", "business"},
            {"finance", "finance"},
            {"life-management", "life-management"},
            {"health", "health"},
            {"research", "research"},
            {"security", "security"},
            {"infrastructure", "infrastructure"},
            {"automation", "automation"},
            {"robotics", "robotics"},
            {"communications", "communications"},
            {"creative", "creative"},
            {"intelligence", "intelligence"},
            {"governance", "governance"},
            {"federation", "federation"},
        };
        for (auto& d : domains)
        {
            auto r = host.Workspace().Create(d[0], d[1]);
            if (r.Ok())
                std::cout << "created " << d[0] << '\n';
            else
                std::cout << "skip " << d[0] << " (exists or error)\n";
        }
        host.Close();
        return 0;
    }

    if (cmd == "agent-add-brief")
    {
        sovereign::agent::ScheduledJob j;
        j.kind = sovereign::agent::JobKind::BriefSnapshot;
        j.name = "daily-brief";
        j.interval_seconds = argc >= 3 ? std::stoull(argv[2]) : 86400ULL;
        j.enabled = true;
        auto r = host.Agent().Add(j);
        if (!r.Ok())
        {
            std::cerr << "agent-add-brief failed\n";
            host.Close();
            return 1;
        }
        std::cout << "job_added interval=" << j.interval_seconds << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "agent-list")
    {
        auto r = host.Agent().List();
        if (!r.Ok())
        {
            host.Close();
            return 1;
        }
        for (const auto& j : r.value)
        {
            std::cout << j.name << " kind=" << static_cast<int>(j.kind)
                      << " interval=" << j.interval_seconds
                      << " last=" << j.last_run_unix
                      << " enabled=" << (j.enabled ? 1 : 0) << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "agent-tick")
    {
        using namespace std::chrono;
        const auto now = static_cast<std::uint64_t>(
            duration_cast<seconds>(system_clock::now().time_since_epoch())
                .count());
        auto due = host.Agent().Due(now);
        if (!due.Ok())
        {
            host.Close();
            return 1;
        }
        int ran = 0;
        for (const auto& j : due.value)
        {
            if (j.kind == sovereign::agent::JobKind::BriefSnapshot ||
                j.kind == sovereign::agent::JobKind::MemoryDigest)
            {
                auto brief = host.Briefing().Build();
                sovereign::memory::MemoryRecord rec;
                rec.tags = {"agent", "brief", j.name};
                rec.body = brief.rendered_text;
                auto app = host.Memory().Append(rec);
                if (app.Ok())
                {
                    std::cout << "ran " << j.name << " saved_memory\n";
                    ++ran;
                }
            }
            sovereign::agent::JobId id = j.id;
            static_cast<void>(host.Agent().MarkRun(id, now));
        }
        std::cout << "agent-tick jobs_run=" << ran << '\n';
        host.Close();
        return 0;
    }


    if (cmd == "semantic-add" && argc >= 4)
    {
        const std::string workspace = argv[2];
        std::string text;
        for (int i = 3; i < argc; ++i)
        {
            if (i > 3)
                text.push_back(' ');
            text += argv[i];
        }
        auto r = host.Semantic().Upsert(text, {"cli"}, workspace);
        if (!r.Ok())
        {
            std::cerr << "semantic-add failed\n";
            host.Close();
            return 1;
        }
        std::cout << "semantic_ok\n"; // model recorded in store
        host.Close();
        return 0;
    }

    if (cmd == "semantic-query" && argc >= 4)
    {
        const std::string workspace = argv[2];
        std::string q;
        for (int i = 3; i < argc; ++i)
        {
            if (i > 3)
                q.push_back(' ');
            q += argv[i];
        }
        auto r = host.Semantic().Query(q, workspace, 5);
        if (!r.Ok())
        {
            std::cerr << "semantic-query failed\n";
            host.Close();
            return 1;
        }
        for (const auto& s : r.value)
            std::cout << s.score << ' ' << s.record.text << '\n';
        host.Close();
        return 0;
    }

    if (cmd == "domain-show")
    {
        if (argc >= 3)
        {
            auto* prof = sovereign::domain::FindProfile(argv[2]);
            if (!prof)
            {
                std::cerr << "unknown domain\n";
                host.Close();
                return 1;
            }
            std::cout << "name=" << prof->name << '\n';
            std::cout << "prompt=" << prof->system_prompt << '\n';
            std::cout << "tools=";
            for (std::size_t i = 0; i < prof->allowed_tools.size(); ++i)
            {
                if (i)
                    std::cout << ',';
                std::cout << prof->allowed_tools[i];
            }
            std::cout << '\n';
        }
        else
        {
            for (const auto& prof : sovereign::domain::BuiltinProfiles())
                std::cout << prof.name << '\n';
        }
        host.Close();
        return 0;
    }

    if (cmd == "domain-chat" && argc >= 4)
    {
        auto* profile = sovereign::domain::FindProfile(argv[2]);
        if (!profile)
        {
            std::cerr << "unknown domain\n";
            host.Close();
            return 1;
        }
        std::string prompt;
        for (int i = 3; i < argc; ++i)
        {
            if (i > 3)
                prompt.push_back(' ');
            prompt += argv[i];
        }
        std::string context;
        auto sem = host.Semantic().Query(prompt, profile->name, 3);
        if (sem.Ok())
        {
            for (const auto& s : sem.value)
            {
                if (s.score > 0.05f)
                    context += s.record.text + "\n";
            }
        }
        sovereign::model_router::ChatRequest req;
        req.model = host.DefaultModel();
        if (req.model.empty())
        {
            std::cerr << "No Owner-approved local model is configured. Set SOVEREIGN_OLLAMA_MODEL to an installed model tag after review.\n";
            host.Close();
            return 2;
        }
        req.messages.push_back(sovereign::model_router::ChatMessage{
            "system", profile->system_prompt, {}, {}});
        if (!context.empty())
            req.messages.push_back(sovereign::model_router::ChatMessage{
                "system", std::string("Relevant memory:\n") + context, {}, {}});
        req.messages.push_back(
            sovereign::model_router::ChatMessage{"user", prompt, {}, {}});
        for (const auto& tool : profile->allowed_tools)
        {
            sovereign::model_router::ToolDefinition td;
            td.name = tool;
            td.description = "Domain-allowed tool: " + tool;
            td.parameters_json = "{\"type\":\"object\",\"properties\":{}}";
            req.tools.push_back(td);
        }
        auto r = host.Models().Chat(req);
        if (!r.Ok() || !r.value.ok)
        {
            std::cerr << "domain-chat failed (Ollama up?)\n";
            host.Close();
            return 1;
        }
        std::cout << r.value.content << '\n';
        sovereign::domain::DomainToolRunner runner(
            host.Memory(), host.Semantic(), &host.Metrics(), "domain_cli");
        for (const auto& tc : r.value.tool_calls)
        {
            sovereign::domain::ToolCallRequest req;
            req.name = tc.name;
            req.arguments_json = tc.arguments_json;
            auto tr = runner.Run(*profile, req);
            if (!tr.allowed)
                std::cout << "tool_blocked name=" << tc.name << '\n';
            else
                std::cout << "tool_result name=" << tc.name
                          << " ok=" << (tr.ok ? 1 : 0)
                          << " detail=" << tr.detail << '\n';
        }
        host.Close();
        return 0;
    }


    if (cmd == "peer-export" && argc >= 3)
    {
        bool as_json = false, legacy_approve = false;
        std::string decision_hex;
        std::filesystem::path dest_dir;
        std::vector<std::string> workspaces;
        for (int i = 2; i < argc; ++i)
        {
            const std::string value = argv[i];
            if (value == "--json") as_json = true;
            else if (value == "--approve") legacy_approve = true;
            else if (value == "--decision-id" && i + 1 < argc) decision_hex = argv[++i];
            else if (value == "--workspace" && i + 1 < argc) workspaces.emplace_back(argv[++i]);
            else if (dest_dir.empty()) dest_dir = value;
            else { std::cerr << "unexpected peer-export argument\n"; host.Close(); return 2; }
        }
        if (legacy_approve || dest_dir.empty() || workspaces.empty())
        {
            std::cerr << "usage: peer-export <dest-dir> --workspace <slug>... [--decision-id HEX]\n";
            host.Close(); return 2;
        }
        std::sort(workspaces.begin(), workspaces.end());
        if (std::adjacent_find(workspaces.begin(), workspaces.end()) != workspaces.end() ||
            !std::all_of(workspaces.begin(), workspaces.end(), [](const std::string& slug) {
                return sovereign::workspace::FindBlueprint(slug) != nullptr;
            }))
        {
            std::cerr << "invalid_workspace_scope\n"; host.Close(); return 2;
        }
        const auto sync_gate = host.Gate().RequireForAction("peer_sync");
        if (!sync_gate.allowed)
        {
            std::cerr << "capability_denied id=" << sync_gate.capability_id
                      << " reason=" << sync_gate.reason << "\n";
            host.Close(); return 3;
        }
        std::string scope;
        for (const auto& workspace : workspaces) { if (!scope.empty()) scope += ','; scope += workspace; }
        const std::string summary = dest_dir.string() + "|" + scope;
        if (decision_hex.empty())
        {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "peer.export", summary, error);
            if (as_json)
                std::cout << "{\"exported\":false,\"status\":\"pending_approval\",\"workspaces\":\""
                          << scope << "\",\"decision_hex\":\"" << pending << "\"}\n";
            else std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close(); return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        sovereign::PrincipalId actor{};
        if (!VerifyOwnerDecision(host, decision_hex, "peer.export", summary, approval_error, &actor))
        {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            host.Close(); return 3;
        }
        const auto exported = host.Peer().ExportTo(dest_dir, actor, workspaces);
        if (!exported.Ok())
        {
            std::cerr << "peer_export_failed error=" << sovereign::sync::PeerErrorName(exported.error) << "\n";
            host.Close(); return 1;
        }
        if (as_json)
            std::cout << "{\"exported\":true,\"bundle\":\"" << JsonEscape(exported.value.path)
                      << "\",\"workspaces\":\"" << scope << "\",\"goals\":" << exported.value.goals
                      << ",\"memory\":" << exported.value.memory
                      << ",\"audit\":0,\"content_digest\":\"" << exported.value.content_digest << "\"}\n";
        else
            std::cout << "bundle=" << exported.value.path << " workspaces=" << scope
                      << " goals=" << exported.value.goals << " memory=" << exported.value.memory
                      << " audit=0 digest=" << exported.value.content_digest << "\n";
        host.Close(); return 0;
    }

    if (cmd == "peer-import" && argc >= 3)
    {
        bool as_json = false, legacy_approve = false;
        std::string decision_hex;
        std::filesystem::path bundle_dir;
        std::vector<std::string> workspaces;
        for (int i = 2; i < argc; ++i)
        {
            const std::string value = argv[i];
            if (value == "--json") as_json = true;
            else if (value == "--approve") legacy_approve = true;
            else if (value == "--decision-id" && i + 1 < argc) decision_hex = argv[++i];
            else if (value == "--workspace" && i + 1 < argc) workspaces.emplace_back(argv[++i]);
            else if (bundle_dir.empty()) bundle_dir = value;
            else { std::cerr << "unexpected peer-import argument\n"; host.Close(); return 2; }
        }
        if (legacy_approve || bundle_dir.empty() || workspaces.empty())
        {
            std::cerr << "usage: peer-import <bundle-dir> --workspace <slug>... [--decision-id HEX]\n";
            host.Close(); return 2;
        }
        std::sort(workspaces.begin(), workspaces.end());
        if (std::adjacent_find(workspaces.begin(), workspaces.end()) != workspaces.end() ||
            !std::all_of(workspaces.begin(), workspaces.end(), [](const std::string& slug) {
                return sovereign::workspace::FindBlueprint(slug) != nullptr;
            }))
        {
            std::cerr << "invalid_workspace_scope\n"; host.Close(); return 2;
        }
        const auto sync_gate = host.Gate().RequireForAction("peer_sync");
        if (!sync_gate.allowed)
        {
            std::cerr << "capability_denied id=" << sync_gate.capability_id
                      << " reason=" << sync_gate.reason << "\n";
            host.Close(); return 3;
        }
        const auto inspection = host.Peer().Inspect(bundle_dir);
        if (!inspection.Ok())
        {
            std::cerr << "peer_bundle_inspection_failed error=" << sovereign::sync::PeerErrorName(inspection.error) << "\n";
            host.Close(); return 1;
        }
        std::string scope;
        for (const auto& workspace : workspaces) { if (!scope.empty()) scope += ','; scope += workspace; }
        if (inspection.value.workspaces != workspaces)
        {
            std::cerr << "peer_bundle_workspace_scope_mismatch\n"; host.Close(); return 3;
        }
        const std::string summary = bundle_dir.string() + "|" + scope + "|" + inspection.value.content_digest;
        if (decision_hex.empty())
        {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "peer.import", summary, error);
            if (as_json)
                std::cout << "{\"imported\":false,\"status\":\"pending_approval\",\"workspaces\":\""
                          << scope << "\",\"content_digest\":\"" << inspection.value.content_digest
                          << "\",\"decision_hex\":\"" << pending << "\"}\n";
            else std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close(); return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        sovereign::PrincipalId actor{};
        if (!VerifyOwnerDecision(host, decision_hex, "peer.import", summary, approval_error, &actor))
        {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            host.Close(); return 3;
        }
        const auto imported = host.Peer().ImportFrom(bundle_dir, actor, workspaces);
        if (!imported.Ok())
        {
            std::cerr << "peer_import_failed error=" << sovereign::sync::PeerErrorName(imported.error) << "\n";
            host.Close(); return 1;
        }
        if (as_json)
            std::cout << "{\"imported\":true,\"workspaces\":\"" << scope
                      << "\",\"goals\":" << imported.value.goals
                      << ",\"memory\":" << imported.value.memory
                      << ",\"semantic\":" << imported.value.semantic
                      << ",\"audit\":0,\"content_digest\":\"" << imported.value.content_digest << "\"}\n";
        else
            std::cout << "imported workspaces=" << scope << " goals=" << imported.value.goals
                      << " memory=" << imported.value.memory << " semantic=" << imported.value.semantic
                      << " audit=0 digest=" << imported.value.content_digest << "\n";
        host.Close(); return 0;
    }

    if (cmd == "inspect")
    {
        const std::string section = argc >= 3 ? argv[2] : "all";
        if (section == "memory" || section == "all") {
            const auto global_read = host.Gate().RequireForAction("memory_global_read");
            if (!global_read.allowed) {
                std::cerr << "capability_denied id=" << global_read.capability_id
                          << " reason=" << global_read.reason << "\n";
                host.Close(); return 3;
            }
        }
        sovereign::diagnostics::TransparencyService tr(host);
        auto report = tr.BuildSection(section);
        std::cout << report.text;
        host.Close();
        return 0;
    }

    if (cmd == "ask" && argc >= 3)
    {
        std::string q;
        for (int i = 2; i < argc; ++i)
        {
            if (i > 2)
                q.push_back(' ');
            q += argv[i];
        }
        // Map natural questions to transparency sections
        std::string section = "all";
        auto has = [&](const char* s) {
            return q.find(s) != std::string::npos;
        };
        if (has("identity") || has("authority") || has("who"))
            section = "identity";
        else if (has("memory") || has("provenance") || has("remember"))
            section = "memory";
        else if (has("model") || has("provider") || has("routing") || has("ollama"))
            section = "model";
        else if (has("policy"))
            section = "policy";
        else if (has("plan") || has("pending") || has("goal"))
            section = "plans";
        else if (has("approv") || has("denial") || has("denied"))
            section = "approvals";
        else if (has("execut") || has("command"))
            section = "executions";
        else if (has("state") || has("workspace"))
            section = "state";
        else if (has("timing") || has("resource") || has("uptime"))
            section = "timing";
        else if (has("error") || has("recovery"))
            section = "errors";
        else if (has("audit") || has("evidence"))
            section = "audit";
        else if (has("metric") || has("telemetry") || has("observability"))
            section = "observability";
        else if (has("health") || has("subsystem"))
            section = "health";
        else if (has("coverage") || has("spec") || has("complete"))
            section = "coverage";
        if (section == "memory" || section == "all") {
            const auto global_read = host.Gate().RequireForAction("memory_global_read");
            if (!global_read.allowed) {
                std::cerr << "capability_denied id=" << global_read.capability_id
                          << " reason=" << global_read.reason << "\n";
                host.Close(); return 3;
            }
        }
        sovereign::diagnostics::TransparencyService tr(host);
        std::cout << "question=" << q << "\nsection=" << section << "\n";
        std::cout << tr.BuildSection(section).text;
        host.Close();
        return 0;
    }

    if (cmd == "desktop-status")
    {
        const bool as_json = (argc >= 3 && std::string(argv[2]) == "--json");
        const auto st = host.ApiGateway().GetDesktopStatus(10);
        if (as_json)
        {
            std::cout << "{\"mode\":\"" << st.mode << "\","
                      << "\"has_display\":" << (st.has_display ? "true" : "false") << ","
                      << "\"computer_use_enabled\":" << (st.computer_use_enabled ? "true" : "false") << ","
                      << "\"active_purpose_id\":\"" << st.active_purpose_id << "\","
                      << "\"pending_decisions\":" << st.pending_decisions << ","
                      << "\"evidence_files\":" << st.evidence_files << ","
                      << "\"recent_audit_count\":" << st.recent_audit_events.size() << "}\n";
        }
        else
        {
            std::cout << "mode=" << st.mode << "\n"
                      << "has_display=" << (st.has_display ? "1" : "0") << "\n"
                      << "computer_use_enabled=" << (st.computer_use_enabled ? "1" : "0") << "\n"
                      << "active_purpose_id=" << st.active_purpose_id << "\n"
                      << "pending_decisions=" << st.pending_decisions << "\n"
                      << "evidence_files=" << st.evidence_files << "\n"
                      << "recent_audit_count=" << st.recent_audit_events.size() << "\n";
            for (const auto& ev : st.recent_audit_events)
            {
                std::cout << "audit=" << ev << "\n";
            }
        }
        host.Close();
        return 0;
    }

    if (cmd == "session-ensure")
    {
        const bool as_json = (argc >= 3 && std::string(argv[2]) == "--json");
        auto probe = [](const sovereign::os_runtime::SessionServiceEndpoint& ep) -> bool {
            if (ep.port == 0) {
                sovereign::platform::ProcessOptions options;
                options.timeout = std::chrono::milliseconds(1000);
                return RunHostProcess(
                    {"pgrep", "-f", "sovereign-daemon"}, options).Ok();
            }
            if (ep.health_url.rfind("http://localhost:", 0) != 0 &&
                ep.health_url.rfind("http://127.0.0.1:", 0) != 0)
                return false;
            sovereign::common::HttpRequestOptions options;
            options.timeout = std::chrono::milliseconds(1000);
            options.connect_timeout = std::chrono::milliseconds(500);
            options.max_response_bytes = 64 * 1024;
            options.fail_on_http_error = true;
            options.ipv4_only = true;
            options.no_proxy = true;
            return sovereign::common::HttpGet(ep.health_url, options).ok;
        };
        const auto rep = sovereign::os_runtime::ServiceOrchestrator::EvaluateSessionReadiness(probe);
        if (as_json)
        {
            std::cout << "{\"all_ready\":" << (rep.all_ready ? "true" : "false")
                      << ",\"ready_count\":" << rep.ready_count
                      << ",\"total\":" << rep.services.size() << ",\"services\":[";
            for (std::size_t i = 0; i < rep.services.size(); ++i)
            {
                const auto& s = rep.services[i];
                if (i > 0) std::cout << ",";
                std::cout << "{\"name\":\"" << s.name << "\",\"port\":" << s.port
                          << ",\"ready\":" << (s.ready ? "true" : "false") << "}";
            }
            std::cout << "]}\n";
        }
        else
        {
            std::cout << "all_ready=" << (rep.all_ready ? "1" : "0")
                      << " ready_count=" << rep.ready_count << "/" << rep.services.size() << "\n";
            for (const auto& s : rep.services)
                std::cout << "service=" << s.name << " port=" << s.port << " ready=" << (s.ready ? "1" : "0") << "\n";
        }
        host.Close();
        return 0;
    }

    if (cmd == "plan-route" && argc >= 4)
    {
        bool as_json = false;
        int idx = 2;
        if (std::string(argv[idx]) == "--json" && argc >= 5) { as_json = true; ++idx; }
        const std::string ws = argv[idx];
        const std::string act = argv[idx + 1];
        const std::string cap = sovereign::capability::CapabilityGate::CapabilityForAction(act);
        sovereign::node::NodeRegistry reg;
        sovereign::node::PlanRouteDecision dec;
        if (reg.Open(host.DataRoot()) == sovereign::node::NodeError::Ok)
        {
            const auto r = reg.RouteWorkspaceAction(ws, act, cap);
            if (r.Ok()) dec = r.value;
            reg.Close();
        }
        if (as_json)
        {
            std::cout << "{\"allowed\":" << (dec.allowed ? "true" : "false")
                      << ",\"workspace\":\"" << dec.workspace << "\",\"action\":\"" << dec.action
                      << "\",\"capability_id\":\"" << dec.capability_id << "\",\"node\":\"" << dec.node_name
                      << "\",\"workspace_context_identity\":\""
                      << dec.workspace_context_identity
                      << "\",\"endpoint\":\"" << dec.endpoint << "\",\"reason\":\"" << dec.reason << "\"}\n";
        }
        else
        {
            std::cout << "allowed=" << (dec.allowed ? "1" : "0") << " workspace=" << dec.workspace
                      << " action=" << dec.action << " capability_id=" << dec.capability_id
                      << " context=" << dec.workspace_context_identity
                      << " node=" << dec.node_name << " endpoint=" << dec.endpoint
                      << " reason=" << dec.reason << "\n";
        }
        host.Close();
        return dec.allowed ? 0 : 1;
    }

    if (cmd == "node-execute" && argc >= 4)
    {
        bool as_json = false;
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--json") as_json = true;
            else if (value == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else args.push_back(value);
        }
        if (args.size() < 2) {
            std::cerr << "usage: node-execute [--json] [--decision-id HEX] <workspace> <action> [payload...]\n";
            host.Close();
            return 2;
        }
        const std::string ws = args[0];
        const std::string act = args[1];
        std::string payload;
        for (std::size_t i = 2; i < args.size(); ++i) {
            if (!payload.empty()) payload.push_back(' ');
            payload += args[i];
        }
        const std::string decision_summary = ws + ":" + act + ":" + payload;
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "node.execute", decision_summary, error);
            if (as_json)
                std::cout << "{\"executed\":false,\"status\":\"pending_approval\",\"workspace\":\""
                          << JsonEscape(ws) << "\",\"decision_hex\":\"" << pending << "\"}\n";
            else
                std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close();
            return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "node.execute", decision_summary, approval_error)) {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            host.Close();
            return 3;
        }
        const auto execute_gate = host.Gate().RequireForAction("execute");
        const auto action_gate = host.Gate().RequireForAction(act);
        sovereign::node::NodeExecutionReport rep;
        rep.workspace = ws;
        rep.action = act;
        rep.capability_id = action_gate.capability_id;
        if (!execute_gate.allowed)
            rep.reason = "host_execute_denied:" + execute_gate.reason;
        else if (!action_gate.allowed)
            rep.reason = "action_capability_denied:" + action_gate.reason;
        else
        {
            const auto res = host.Nodes().ExecuteOnBoundNode(ws, act, action_gate.capability_id, payload);
            if (res.Ok()) rep = res.value;
            else rep.reason = "node_route_lookup_failed";
        }
        sovereign::audit::AuditEntry ae;
        ae.category = "federation";
        ae.action = rep.executed ? "node.execute.allowed" :
            (rep.reason == "runtime_adapter_unavailable" ? "node.execute.unavailable" : "node.execute.denied");
        ae.subject = rep.node_id_hex.empty() ? ws : rep.node_id_hex;
        ae.detail = "ws=" + ws + " action=" + act + " reason=" + rep.reason +
                    " decision=" + decision_hex;
        (void)host.Audit().Append(ae);
        if (as_json)
        {
            std::cout << "{\"executed\":" << (rep.executed ? "true" : "false")
                      << ",\"workspace\":\"" << JsonEscape(rep.workspace) << "\",\"action\":\"" << JsonEscape(rep.action)
                      << "\",\"node_id\":\"" << rep.node_id_hex << "\",\"node\":\"" << JsonEscape(rep.node_name)
                      << "\",\"workspace_context_identity\":\""
                      << JsonEscape(rep.workspace_context_identity)
                      << "\",\"reason\":\"" << JsonEscape(rep.reason) << "\",\"audit_logged\":true}\n";
        }
        else
        {
            std::cout << "executed=" << (rep.executed ? "1" : "0") << " workspace=" << rep.workspace
                      << " action=" << rep.action << " node_id=" << rep.node_id_hex
                      << " context=" << rep.workspace_context_identity
                      << " node=" << rep.node_name << " reason=" << rep.reason << " audit_logged=1\n";
        }
        host.Close();
        return rep.executed ? 0 :
            (rep.reason == "runtime_adapter_unavailable" ? 4 : 3);
    }

    if ((cmd == "core-backup" || cmd == "core-restore") && argc >= 3)
    {
        bool as_json = false;
        int idx = 2;
        if (std::string(argv[idx]) == "--json" && argc >= 4) { as_json = true; ++idx; }
        const std::filesystem::path snap_dir = argv[idx];
        sovereign::archive::CoreBackupReport rep;
        auto recovery_passphrase = ReadRecoveryPassphrase();
        if (recovery_passphrase.empty())
            rep.detail = "passphrase_missing";
        else if (cmd == "core-backup")
            rep = sovereign::archive::ArchiveService::CreateCoreSnapshot(
                host.DataRoot(), snap_dir, recovery_passphrase.value);
        else
            rep = sovereign::archive::ArchiveService::RestoreCoreSnapshot(
                snap_dir, host.DataRoot(), recovery_passphrase.value);
        sovereign::audit::AuditEntry ae;
        ae.category = "ha";
        ae.action = cmd;
        ae.subject = snap_dir.string();
        ae.detail = "ok=" + std::string(rep.ok ? "1" : "0") + " checksum=" + rep.checksum_hex + " detail=" + rep.detail;
        (void)host.Audit().Append(ae);
        if (as_json)
        {
            std::cout << "{\"ok\":" << (rep.ok ? "true" : "false")
                      << ",\"op\":\"" << cmd << "\",\"files\":" << rep.file_count
                      << ",\"bytes\":" << rep.total_bytes << ",\"checksum\":\"" << rep.checksum_hex
                      << "\",\"detail\":\"" << rep.detail << "\"}\n";
        }
        else
        {
            std::cout << "ok=" << (rep.ok ? "1" : "0") << " op=" << cmd << " files=" << rep.file_count
                      << " bytes=" << rep.total_bytes << " checksum=" << rep.checksum_hex
                      << " detail=" << rep.detail << "\n";
        }
        host.Close();
        return rep.ok ? 0 : 1;
    }

    if (cmd == "migration-export" || cmd == "migration-verify" || cmd == "migration-import")
    {
        bool as_json = false;
        int idx = 2;
        if (idx < argc && std::string(argv[idx]) == "--json")
        {
            as_json = true;
            ++idx;
        }
        const int remaining = argc - idx;
        if (remaining < 1 ||
            (cmd == "migration-verify" && remaining != 1) ||
            (cmd == "migration-import" && remaining > 2))
        {
            std::cerr << "usage: sovereign-cli " << cmd;
            if (cmd == "migration-export")
                std::cerr << " [--json] <bundle-path> [workspace-slug...]";
            else if (cmd == "migration-verify")
                std::cerr << " [--json] <bundle-path>";
            else
                std::cerr << " [--json] <bundle-path> [target-data-root]";
            std::cerr << "\n";
            host.Close();
            return 2;
        }

        const std::filesystem::path bundle_path(argv[idx]);
        sovereign::archive::MigrationBundleReport rep;
        rep.bundle_path = bundle_path;
        auto passphrase = ReadRecoveryPassphrase();
        if (passphrase.empty())
        {
            rep.detail = "passphrase_missing";
        }
        else if (cmd == "migration-export")
        {
            std::vector<std::string> workspace_slugs;
            for (int i = idx + 1; i < argc; ++i)
                workspace_slugs.emplace_back(argv[i]);
            rep = sovereign::archive::ArchiveService::CreateMigrationBundle(
                host.DataRoot(), bundle_path, passphrase.value, workspace_slugs);
        }
        else if (cmd == "migration-verify")
        {
            rep = sovereign::archive::ArchiveService::VerifyMigrationBundle(
                bundle_path, passphrase.value);
        }
        else
        {
            const std::filesystem::path target_data_root =
                remaining == 2 ? std::filesystem::path(argv[idx + 1]) : host.DataRoot();
            rep = sovereign::archive::ArchiveService::RestoreMigrationBundle(
                bundle_path, passphrase.value, target_data_root);
        }

        if (cmd == "migration-import")
        {
            host_opened = host.Open();
            if (!host_opened && rep.ok)
            {
                rep.ok = false;
                rep.detail = "restore_succeeded_host_reopen_failed";
            }
        }

        sovereign::audit::AuditEntry ae;
        ae.category = "ha/migration";
        ae.action = cmd;
        ae.subject = bundle_path.string();
        ae.detail = "ok=" + std::string(rep.ok ? "1" : "0") +
            " files=" + std::to_string(rep.file_count) +
            " bytes=" + std::to_string(rep.bytes) +
            " secrets_excluded=" + std::to_string(rep.secrets_excluded) +
            " detail=" + rep.detail;
        if (host_opened)
            (void)host.Audit().Append(ae);

        if (as_json)
        {
            const auto json_escape = [](const std::string& value) {
                std::string escaped;
                for (const unsigned char ch : value)
                {
                    switch (ch)
                    {
                    case '"': escaped += "\\\""; break;
                    case '\\': escaped += "\\\\"; break;
                    case '\b': escaped += "\\b"; break;
                    case '\f': escaped += "\\f"; break;
                    case '\n': escaped += "\\n"; break;
                    case '\r': escaped += "\\r"; break;
                    case '\t': escaped += "\\t"; break;
                    default:
                        if (ch < 0x20)
                        {
                            static constexpr char hex[] = "0123456789abcdef";
                            escaped += "\\u00";
                            escaped += hex[ch >> 4];
                            escaped += hex[ch & 0x0f];
                        }
                        else
                        {
                            escaped += static_cast<char>(ch);
                        }
                    }
                }
                return escaped;
            };
            std::cout << "{\"ok\":" << (rep.ok ? "true" : "false")
                      << ",\"bundle\":\"" << json_escape(rep.bundle_path.string())
                      << "\",\"files\":" << rep.file_count
                      << ",\"bytes\":" << rep.bytes
                      << ",\"secrets_excluded\":" << rep.secrets_excluded
                      << ",\"detail\":\"" << json_escape(rep.detail) << "\"}\n";
        }
        else
        {
            std::cout << "ok=" << (rep.ok ? "1" : "0")
                      << " bundle=" << rep.bundle_path.string()
                      << " files=" << rep.file_count
                      << " bytes=" << rep.bytes
                      << " secrets_excluded=" << rep.secrets_excluded
                      << " detail=" << rep.detail << "\n";
        }
        host.Close();
        return rep.ok ? 0 : 1;
    }

    if (cmd == "profile-check")
    {
        const bool as_json = (argc >= 3 && std::string(argv[2]) == "--json");
        const char* env_prof = std::getenv("SOVEREIGN_PROFILE");
        const bool is_nixos = std::filesystem::exists("/etc/NIXOS") || (env_prof != nullptr && std::string(env_prof) == "nixos-sovereign");
        const std::string profile = is_nixos ? "nixos-sovereign" : "host-pop";
        const bool has_flake = std::filesystem::exists("flake.nix") || std::filesystem::exists("../flake.nix");
        const bool has_node_mod = std::filesystem::exists("nix/modules/sovereign-node.nix") || std::filesystem::exists("../nix/modules/sovereign-node.nix");
        if (as_json)
        {
            std::cout << "{\"profile\":\"" << profile << "\",\"is_nixos\":" << (is_nixos ? "true" : "false")
                      << ",\"flake_present\":" << (has_flake ? "true" : "false")
                      << ",\"node_module_present\":" << (has_node_mod ? "true" : "false") << "}\n";
        }
        else
        {
            std::cout << "profile=" << profile << " is_nixos=" << (is_nixos ? "1" : "0")
                      << " flake_present=" << (has_flake ? "1" : "0")
                      << " node_module_present=" << (has_node_mod ? "1" : "0") << "\n";
        }
        host.Close();
        return 0;
    }

    if (cmd == "fleet-dispatch" && argc >= 5) {
        bool json = false;
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) {
            const std::string value = argv[i];
            if (value == "--json") json = true;
            else if (value == "--decision-id" && i + 1 < argc)
                decision_hex = argv[++i];
            else args.push_back(value);
        }
        const std::string ws = args.size() > 0 ? args.at(0) : "";
        const std::string act = args.size() > 1 ? args.at(1) : "";
        const std::string supplied_cap = args.size() > 2 ? args.at(2) : "";
        const std::string payload = args.size() > 3 ? args.at(3) : "";
        const std::string summary = ws + ":" + act + ":" + supplied_cap + ":" + payload;
        if (decision_hex.empty()) {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "fleet.dispatch", summary, error);
            if (json)
                std::cout << "{\"dispatched\":false,\"status\":\"pending_approval\",\"workspace\":\""
                          << JsonEscape(ws) << "\",\"decision_hex\":\"" << pending << "\"}\n";
            else
                std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close();
            return pending.empty() ? 1 : 0;
        }
        std::string reason;
        if (!VerifyOwnerDecision(host, decision_hex, "fleet.dispatch", summary, reason)) {
            std::cerr << "governance_denied reason=" << reason << "\n";
            host.Close();
            return 3;
        }

        const std::string required_cap =
            sovereign::capability::CapabilityGate::CapabilityForAction(act);
        const auto execute_gate = host.Gate().RequireForAction("execute");
        const auto capability_gate = host.Gate().Require(required_cap);
        std::string node_name;
        std::string context;
        bool executed = false;
        if (supplied_cap != required_cap)
            reason = "capability_scope_mismatch";
        else if (!execute_gate.allowed)
            reason = "host_execute_denied:" + execute_gate.reason;
        else if (!capability_gate.allowed)
            reason = "action_capability_denied:" + capability_gate.reason;
        else {
            const auto route = host.Nodes().RouteWorkspaceAction(ws, act, required_cap);
            if (!route.Ok()) reason = "route_lookup_failed";
            else if (!route.value.allowed) reason = route.value.reason;
            else {
                node_name = route.value.node_name;
                context = route.value.workspace_context_identity;
                const auto result = host.Nodes().ExecuteOnBoundNode(ws, act, required_cap, payload);
                if (result.Ok()) {
                    executed = result.value.executed;
                    reason = result.value.reason;
                    node_name = result.value.node_name;
                    context = result.value.workspace_context_identity;
                } else reason = "node_execution_unavailable";
            }
        }
        sovereign::audit::AuditEntry ae;
        ae.category = "federation";
        ae.action = executed ? "fleet.dispatch.completed" : "fleet.dispatch.blocked";
        ae.subject = ws + ":" + act;
        ae.detail = "node=" + node_name + " reason=" + reason +
                    " decision=" + decision_hex + " failover=0";
        (void)host.Audit().Append(ae);
        if (json)
            std::cout << "{\"dispatched\":" << (executed ? "true" : "false")
                      << ",\"workspace\":\"" << JsonEscape(ws)
                      << "\",\"workspace_context_identity\":\"" << JsonEscape(context)
                      << "\",\"node\":\"" << JsonEscape(node_name)
                      << "\",\"failover_triggered\":false,\"reason\":\""
                      << JsonEscape(reason) << "\"}\n";
        else
            std::cout << "dispatched=" << (executed ? 1 : 0) << " context=" << context
                      << " node=" << node_name << " failover=0 reason=" << reason << "\n";
        host.Close();
        return executed ? 0 : (reason == "runtime_adapter_unavailable" ? 4 : 3);
    }
    if (cmd == "workspace-catalog") {
        const auto& all = sovereign::workspace::StagedBlueprints();
        std::cout << "{\"count\":" << all.size() << ",\"blueprints\":[";
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (i) std::cout << ',';
            std::cout << "{\"slug\":\"" << all[i].slug << "\",\"title\":\"" << all[i].title << "\",\"authority_boundary\":\"" << all[i].authority_boundary << "\",\"maturity\":\"" << all[i].maturity << "\",\"store\":\"repoman+flatpak\",\"terminal\":\"tmux+konsole\",\"integrations\":" << all[i].integrations.size() << '}';
        }
        std::cout << "]}\n"; host.Close(); return 0;
    }
    if (cmd == "workspace-contract-list") {
        for (const auto& blueprint : sovereign::workspace::StagedBlueprints()) {
            std::cout << "{\"slug\":\"" << blueprint.slug
                      << "\",\"title\":\"" << blueprint.title
                      << "\",\"role\":\"" << blueprint.role
                      << "\",\"authority_boundary\":\"" << blueprint.authority_boundary
                      << "\",\"maturity\":\"" << blueprint.maturity << "\"}\n";
        }
        host.Close();
        return 0;
    }
    if (cmd == "fleet-discover") {
        bool json = false; std::vector<std::string> tg;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--json") json = true;
            else if (a == "--probe" && i + 1 < argc) {
                std::string s = argv[++i]; std::size_t q = 0;
                while (q <= s.size()) { auto k = s.find(',', q); tg.push_back(k == std::string::npos ? s.substr(q) : s.substr(q, k - q)); if (k == std::string::npos) break; q = k + 1; }
            }
        }
        if (!tg.empty())
        {
            std::cerr << "fleet_discover_remote_probe_unavailable reason=network_scope_not_owner_approved\n";
            host.Close();
            return 3;
        }
        auto f = host.Nodes().DiscoverCandidates(tg);
        sovereign::audit::AuditEntry ae; ae.category = "federation"; ae.action = "fleet.discover"; ae.subject = "candidates=" + std::to_string(f.size()); ae.detail = "authority=none_unenrolled";
        (void)host.Audit().Append(ae);
        if (json) {
            std::cout << "{\"discovered\":" << f.size() << ",\"authority\":\"none_unenrolled\",\"candidates\":[";
            for (std::size_t i = 0; i < f.size(); ++i) {
                if (i) std::cout << ',';
                std::cout << "{\"name\":\"" << f[i].name << "\",\"endpoint\":\"" << f[i].endpoint << "\",\"role_hint\":\"" << f[i].role_hint << "\",\"cores\":" << f[i].cpu_cores << ",\"ram_mb\":" << f[i].ram_mb << ",\"staged\":" << (f[i].staged ? "true" : "false") << '}';
            }
            std::cout << "]}\n";
        } else for (const auto& x : f) std::cout << "candidate=" << x.name << " endpoint=" << x.endpoint << " role_hint=" << x.role_hint << " authority=none_unenrolled\n";
        host.Close(); return 0;
    }
    if (cmd == "fleet-status")
    {
        const bool as_json = (argc >= 3 && std::string(argv[2]) == "--json");
        const auto fs = host.Nodes().GetFleetSummary();
        if (as_json)
        {
            std::cout << "{\"total_nodes\":" << fs.total_nodes << ",\"healthy_nodes\":" << fs.healthy_nodes
                      << ",\"bound_workspaces\":" << fs.bound_workspaces << ",\"target_capacity\":" << fs.target_capacity << "}\n";
        }
        else
        {
            std::cout << "total_nodes=" << fs.total_nodes << " healthy_nodes=" << fs.healthy_nodes
                      << " bound_workspaces=" << fs.bound_workspaces << " target_capacity=" << fs.target_capacity << "\n";
        }
        host.Close();
        return 0;
    }
    if (cmd == "node-replace" && argc >= 4)
    {
        bool as_json = false;
        int idx = 2;
        if (std::string(argv[idx]) == "--json" && argc >= 5) { as_json = true; ++idx; }
        const std::string ws = argv[idx];
        const std::string new_name = argv[idx + 1];
        const std::string ep = (argc > idx + 2) ? argv[idx + 2] : "";
        const auto r = host.Nodes().ReplaceWorkspaceNode(ws, new_name, ep);
        const std::string hex = r.Ok() ? sovereign::node::NodeRegistry::IdHex(r.value) : "";
        sovereign::audit::AuditEntry ae;
        ae.category = "federation";
        ae.action = "node.replace";
        ae.subject = hex.empty() ? ws : hex;
        ae.detail = "ws=" + ws + " new_node=" + new_name + " ok=" + std::string(r.Ok() ? "1" : "0");
        (void)host.Audit().Append(ae);
        if (as_json)
            std::cout << "{\"replaced\":false,\"runtime_migrated\":false,\"reason\":\""
                      << (r.error == sovereign::node::NodeError::RuntimeUnavailable ? "runtime_adapter_unavailable" : "replacement_denied")
                      << "\",\"workspace\":\"" << JsonEscape(ws) << "\",\"node\":\"" << JsonEscape(new_name) << "\"}\n";
        else
            std::cout << "replaced=0 runtime_migrated=0 reason="
                      << (r.error == sovereign::node::NodeError::RuntimeUnavailable ? "runtime_adapter_unavailable" : "replacement_denied")
                      << " workspace=" << ws << " node=" << new_name << "\n";
        host.Close();
        return r.Ok() ? 0 : (r.error == sovereign::node::NodeError::RuntimeUnavailable ? 4 : 1);
    }

    if (cmd == "verify-outcome" && argc >= 5)
    {
        bool as_json = false;
        int idx = 2;
        if (std::string(argv[idx]) == "--json" && argc >= 6) { as_json = true; ++idx; }
        const std::string act = argv[idx];
        const std::string exp = argv[idx + 1];
        std::string obs;
        for (int i = idx + 2; i < argc; ++i) { if (!obs.empty()) obs.push_back(' '); obs += argv[i]; }
        const auto rec = sovereign::executor::ActionExecutor::VerifyOutcome(act, "token_match", exp, obs);
        sovereign::audit::AuditEntry ae;
        ae.category = "verification";
        ae.action = rec.verified ? "outcome.verified" : "outcome.failed";
        ae.subject = act;
        ae.detail = "hash=" + rec.evidence_hash + " detail=" + rec.observed_detail;
        (void)host.Audit().Append(ae);
        if (as_json)
            std::cout << "{\"verified\":" << (rec.verified ? "true" : "false") << ",\"action\":\"" << rec.action
                      << "\",\"evidence_hash\":\"" << rec.evidence_hash << "\",\"detail\":\"" << rec.observed_detail << "\"}\n";
        else
            std::cout << "verified=" << (rec.verified ? "1" : "0") << " action=" << rec.action
                      << " evidence_hash=" << rec.evidence_hash << " detail=" << rec.observed_detail << "\n";
        host.Close();
        return rec.verified ? 0 : 1;
    }
    if (cmd == "goal-execute" && argc >= 4)
    {
        bool as_json = false;
        std::string decision_hex;
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i)
        {
            const std::string value = argv[i];
            if (value == "--json") as_json = true;
            else if (value == "--decision-id" && i + 1 < argc) decision_hex = argv[++i];
            else args.push_back(value);
        }
        if (args.size() < 2)
        {
            std::cerr << "usage: goal-execute [--json] [--decision-id HEX] <workspace> <goal...>\n";
            host.Close(); return 2;
        }
        const std::string ws = args[0];
        std::string goal;
        for (std::size_t i = 1; i < args.size(); ++i)
        { if (!goal.empty()) goal.push_back(' '); goal += args[i]; }
        const std::string summary = ws + ":" + goal;
        if (decision_hex.empty())
        {
            std::string error;
            const auto pending = RequestOwnerDecision(host, "goal.execute", summary, error);
            if (as_json)
                std::cout << "{\"executed\":false,\"verified\":false,\"status\":\"pending_approval\",\"workspace\":\""
                          << JsonEscape(ws) << "\",\"decision_hex\":\"" << pending << "\"}\n";
            else std::cout << "status=pending_approval decision_hex=" << pending << "\n";
            host.Close(); return pending.empty() ? 1 : 0;
        }
        std::string approval_error;
        if (!VerifyOwnerDecision(host, decision_hex, "goal.execute", summary, approval_error))
        {
            std::cerr << "governance_denied reason=" << approval_error << "\n";
            host.Close(); return 3;
        }
        const std::string act = "browser_open";
        const auto execute_gate = host.Gate().RequireForAction("execute");
        const auto action_gate = host.Gate().RequireForAction(act);
        sovereign::node::NodeExecutionReport ex;
        ex.workspace = ws;
        ex.action = act;
        if (!execute_gate.allowed)
            ex.reason = "host_execute_denied:" + execute_gate.reason;
        else if (!action_gate.allowed)
            ex.reason = "action_capability_denied:" + action_gate.reason;
        else
        {
            const auto r = host.Nodes().ExecuteOnBoundNode(ws, act, action_gate.capability_id, goal);
            if (r.Ok()) ex = r.value;
            else ex.reason = "node_route_lookup_failed";
        }
        const auto ver = sovereign::executor::ActionExecutor::VerifyOutcome(
            act, "non_empty_output", ex.executed ? ex.output : "", ex.reason);
        sovereign::audit::AuditEntry ae;
        ae.category = "closed_loop";
        ae.action = ver.verified ? "goal.verified" : "goal.unverified";
        ae.subject = ws;
        ae.detail = "goal=" + goal + " node=" + ex.node_name + " reason=" + ex.reason +
                    " decision=" + decision_hex + " hash=" + ver.evidence_hash;
        (void)host.Audit().Append(ae);
        sovereign::memory::MemoryRecord mr;
        mr.metadata.workspace = ws;
        mr.tags = {"closed_loop", ver.verified ? "verified" : "unverified", ws};
        mr.body = "goal=" + goal + " node=" + ex.node_name + " executed=" + std::string(ex.executed ? "1" : "0") +
                  " verified=" + std::string(ver.verified ? "1" : "0") + " reason=" + ex.reason + " hash=" + ver.evidence_hash;
        const auto memory_saved = host.Memory().Append(mr).Ok();
        if (as_json)
            std::cout << "{\"executed\":" << (ex.executed ? "true" : "false")
                      << ",\"verified\":" << (ver.verified ? "true" : "false")
                      << ",\"workspace\":\"" << JsonEscape(ws)
                      << "\",\"node\":\"" << JsonEscape(ex.node_name)
                      << "\",\"reason\":\"" << JsonEscape(ex.reason)
                      << "\",\"evidence_hash\":\"" << ver.evidence_hash
                      << "\",\"memory_recorded\":" << (memory_saved ? "true" : "false") << "}\n";
        else
            std::cout << "executed=" << (ex.executed ? 1 : 0) << " verified=" << (ver.verified ? 1 : 0)
                      << " workspace=" << ws << " node=" << ex.node_name << " reason=" << ex.reason
                      << " evidence_hash=" << ver.evidence_hash << " memory_recorded=" << (memory_saved ? 1 : 0) << "\n";
        host.Close();
        return ver.verified ? 0 : (ex.reason == "runtime_adapter_unavailable" ? 4 : 1);
    }

    if (cmd == "curiosity-propose" ||
        cmd == "curiosity-investigate" ||
        cmd == "curiosity-investigation-list" ||
        cmd == "curiosity-investigation-status" ||
        cmd == "curiosity-investigation-reintegrate")
    {
        const bool valid_arguments =
            (cmd == "curiosity-propose" && argc == 2) ||
            (cmd == "curiosity-investigate" && argc == 5 &&
             std::string(argv[3]) == "--approve") ||
            ((cmd == "curiosity-investigation-list" ||
              cmd == "curiosity-investigation-status") && argc == 2) ||
            (cmd == "curiosity-investigation-reintegrate" && argc >= 4);
        if (!valid_arguments)
        {
            std::cerr << "usage: sovereign-cli curiosity-propose\n"
                      << "       sovereign-cli curiosity-investigate <session-id> --approve <decision-id>\n"
                      << "       sovereign-cli curiosity-investigation-list\n"
                      << "       sovereign-cli curiosity-investigation-status\n"
                      << "       sovereign-cli curiosity-investigation-reintegrate <session-id> <findings...>\n";
            host.Close();
            return 2;
        }

        auto& curiosity = host.Curiosity();
        if (!curiosity.Open(host.DataRoot() / "curiosity"))
        {
            std::cerr << "curiosity investigation storage unavailable\n";
            host.Close();
            return 1;
        }

        sovereign::PrincipalId actor{};
        std::array<std::uint8_t, 16> session_bytes{};
        if (LoadSession(cfg.data_root, session_bytes))
        {
            sovereign::identity::SessionId session_id{};
            session_id.bytes = session_bytes;
            const auto session = host.Identity().ValidateSession(session_id);
            if (session.Ok())
                actor = session.value.principal_id;
        }
        auto append_curiosity_audit = [&](const std::string& action,
                                          const std::string& subject,
                                          const std::string& detail) {
            sovereign::audit::AuditEntry entry;
            entry.category = "curiosity";
            entry.action = action;
            entry.actor = actor;
            entry.subject = subject;
            entry.detail = detail;
            return host.Audit().Append(entry).Ok();
        };
        auto finish_curiosity_command = [&](int code) {
            const bool saved = curiosity.Close();
            host.Close();
            return saved ? code : 1;
        };
        auto investigation_status_name = [](sovereign::cognitive::CuriosityInvestigationStatus status) {
            switch (status)
            {
            case sovereign::cognitive::CuriosityInvestigationStatus::Proposed: return "proposed";
            case sovereign::cognitive::CuriosityInvestigationStatus::Running: return "running";
            case sovereign::cognitive::CuriosityInvestigationStatus::Reintegrated: return "reintegrated";
            case sovereign::cognitive::CuriosityInvestigationStatus::Rejected: return "rejected";
            }
            return "unknown";
        };

        if (cmd == "curiosity-propose")
        {
            const auto proposal = curiosity.ProposeNextInvestigation();
            if (!proposal.Ok())
            {
                (void)append_curiosity_audit(
                    "investigation.propose.denied", "interest-graph",
                    "no_ready_topic_or_storage_failure");
                std::cerr << "no investigation topic available from discovery queue or interest graph\n";
                return finish_curiosity_command(1);
            }
            const auto& investigation = proposal.value;
            const std::string id = sovereign::ToHex(investigation.id.bytes);
            (void)append_curiosity_audit(
                "investigation.proposed", id, "topic=" + investigation.topic);
            std::cout << "session_id=" << id << '\n'
                      << "status=" << investigation_status_name(investigation.status) << '\n'
                      << "topic=" << investigation.topic << '\n';
            for (std::size_t i = 0; i < investigation.questions.size(); ++i)
                std::cout << "question" << i + 1 << '=' << investigation.questions[i] << '\n';
            return finish_curiosity_command(0);
        }

        if (cmd == "curiosity-investigate")
        {
            sovereign::cognitive::AnalysisId id{};
            sovereign::governance::DecisionId decision_id{};
            if (!sovereign::FromHex(argv[2], id.bytes) ||
                !sovereign::FromHex(argv[4], decision_id.bytes))
            {
                std::cerr << "invalid investigation or governance decision id\n";
                return finish_curiosity_command(2);
            }
            const auto decision = host.Governance().Get(decision_id);
            if (!decision.Ok() ||
                decision.value.status != sovereign::governance::DecisionStatus::Approved)
            {
                std::cerr << "curiosity investigation requires an approved governance decision\n";
                (void)append_curiosity_audit(
                    "investigation.start.denied", argv[2],
                    "governance_decision=" + std::string(argv[4]));
                return finish_curiosity_command(1);
            }

            const std::string approver = sovereign::ToHex(actor.bytes);
            const auto started = curiosity.ApproveInvestigation(id, approver, argv[4]);
            if (!started.Ok())
            {
                std::cerr << "curiosity investigation could not be started\n";
                (void)append_curiosity_audit(
                    "investigation.start.denied", argv[2],
                    "governance_decision=" + std::string(argv[4]));
                return finish_curiosity_command(1);
            }
            (void)append_curiosity_audit(
                "investigation.started", argv[2],
                "governance_decision=" + std::string(argv[4]));
            std::cout << "session_id=" << argv[2]
                      << " status=running governance_decision_id=" << argv[4] << '\n';
            return finish_curiosity_command(0);
        }

        if (cmd == "curiosity-investigation-reintegrate")
        {
            sovereign::cognitive::AnalysisId id{};
            if (!sovereign::FromHex(argv[2], id.bytes))
            {
                std::cerr << "invalid investigation id\n";
                return finish_curiosity_command(2);
            }
            std::string findings;
            for (int i = 3; i < argc; ++i)
            {
                if (!findings.empty())
                    findings.push_back(' ');
                findings += argv[i];
            }
            const auto reintegrated = curiosity.ReintegrateFindings(id, findings);
            if (!reintegrated.Ok())
            {
                std::cerr << "curiosity findings could not be reintegrated\n";
                (void)append_curiosity_audit(
                    "investigation.reintegrate.denied", argv[2], "invalid_state_or_findings");
                return finish_curiosity_command(1);
            }
            (void)append_curiosity_audit(
                "investigation.reintegrated", argv[2],
                "topic=" + reintegrated.value.topic);
            std::cout << "session_id=" << argv[2]
                      << " status=reintegrated topic=" << reintegrated.value.topic << '\n';
            return finish_curiosity_command(0);
        }

        const auto investigations = curiosity.InvestigationSessions();
        const bool listing = cmd == "curiosity-investigation-list";
        (void)append_curiosity_audit(
            listing ? "investigation.list" : "investigation.status",
            "cli", "count=" + std::to_string(investigations.size()));
        if (listing)
        {
            for (const auto& investigation : investigations)
            {
                std::cout << "session_id=" << sovereign::ToHex(investigation.id.bytes)
                          << " status=" << investigation_status_name(investigation.status)
                          << " topic=" << investigation.topic
                          << " governance_decision_id=" << investigation.governance_decision_id
                          << " findings=" << investigation.findings << '\n';
            }
            if (investigations.empty())
                std::cout << "no investigations\n";
        }
        else
        {
            std::size_t proposed = 0;
            std::size_t running = 0;
            std::size_t reintegrated = 0;
            std::size_t rejected = 0;
            for (const auto& investigation : investigations)
            {
                switch (investigation.status)
                {
                case sovereign::cognitive::CuriosityInvestigationStatus::Proposed: ++proposed; break;
                case sovereign::cognitive::CuriosityInvestigationStatus::Running: ++running; break;
                case sovereign::cognitive::CuriosityInvestigationStatus::Reintegrated: ++reintegrated; break;
                case sovereign::cognitive::CuriosityInvestigationStatus::Rejected: ++rejected; break;
                }
            }
            std::cout << "investigations=" << investigations.size()
                      << " proposed=" << proposed << " running=" << running
                      << " reintegrated=" << reintegrated << " rejected=" << rejected << '\n';
        }
        return finish_curiosity_command(0);
    }

    if (cmd == "curiosity-probe" && argc >= 4)
    {
        bool as_json = false;
        int idx = 2;
        if (std::string(argv[idx]) == "--json" && argc >= 5) { as_json = true; ++idx; }
        const std::string probe_act = argv[idx];
        std::string topic;
        for (int i = idx + 1; i < argc; ++i) { if (!topic.empty()) topic.push_back(' '); topic += argv[i]; }
        sovereign::PrincipalId actor{};
        const auto rep = host.Curiosity().RunBoundedProbe(actor, probe_act, topic);
        sovereign::audit::AuditEntry ae;
        ae.category = "curiosity";
        ae.action = rep.allowed ? "probe.allowed" : "probe.denied";
        ae.subject = rep.topic;
        ae.detail = "action=" + probe_act + " reason=" + rep.reason;
        (void)host.Audit().Append(ae);
        if (rep.allowed)
        {
            sovereign::memory::MemoryRecord mr;
            mr.tags = {"curiosity", "bounded_probe"};
            mr.body = "topic=" + rep.topic + " action=" + probe_act + " questions=" + std::to_string(rep.questions.size());
            (void)host.Memory().Append(mr);
        }
        if (as_json)
        {
            std::cout << "{\"allowed\":" << (rep.allowed ? "true" : "false")
                      << ",\"probe_action\":\"" << rep.probe_action << "\",\"topic\":\"" << rep.topic
                      << "\",\"questions\":" << rep.questions.size() << ",\"reason\":\"" << rep.reason << "\"}\n";
        }
        else
        {
            std::cout << "allowed=" << (rep.allowed ? "1" : "0") << " probe_action=" << rep.probe_action
                      << " topic=" << rep.topic << " questions=" << rep.questions.size()
                      << " reason=" << rep.reason << "\n";
        }
        host.Close();
        return rep.allowed ? 0 : 1;
    }

    if (cmd == "inventory-sync")
    {
        std::vector<std::string> apps;
        if (argc >= 4 && std::string(argv[2]) == "--apps")
        {
            std::string s = argv[3], cur;
            for (char c : s) { if (c == ',') { if (!cur.empty()) apps.push_back(cur); cur.clear(); } else cur.push_back(c); }
            if (!cur.empty()) apps.push_back(cur);
        }
        else
        {
            for (const auto& dir : {std::filesystem::path("/usr/share/applications"), std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : "") / ".local/share/applications"})
            {
                std::error_code ec;
                if (!std::filesystem::exists(dir, ec)) continue;
                for (const auto& e : std::filesystem::directory_iterator(dir, ec))
                    if (e.path().extension() == ".desktop") apps.push_back(e.path().stem().string());
            }
        }
        const auto r = host.Policy().SyncInventoryAllowlist(apps);
        sovereign::audit::AuditEntry ae;
        ae.category = "inventory";
        ae.action = "inventory.sync";
        ae.subject = "allowlist";
        ae.detail = "count=" + std::to_string(r.value);
        (void)host.Audit().Append(ae);
        std::cout << "synced_apps=" << r.value << "\n";
        host.Close();
        return r.Ok() ? 0 : 1;
    }
    if (cmd == "app-check" && argc >= 3)
    {
        bool as_json = false;
        int idx = 2;
        if (std::string(argv[idx]) == "--json" && argc >= 4) { as_json = true; ++idx; }
        const std::string app_id = argv[idx];
        const bool ok = host.Policy().IsInventoryAppAllowed(app_id);
        sovereign::audit::AuditEntry ae;
        ae.category = "inventory";
        ae.action = ok ? "app_open.allowed" : "app_open.denied";
        ae.subject = app_id;
        ae.detail = ok ? "in_unified_inventory" : "not_in_unified_inventory";
        (void)host.Audit().Append(ae);
        if (as_json)
            std::cout << "{\"allowed\":" << (ok ? "true" : "false") << ",\"app_id\":\"" << app_id
                      << "\",\"reason\":\"" << (ok ? "in_unified_inventory" : "not_in_unified_inventory") << "\"}\n";
        else
            std::cout << "allowed=" << (ok ? "1" : "0") << " app_id=" << app_id
                      << " reason=" << (ok ? "in_unified_inventory" : "not_in_unified_inventory") << "\n";
        host.Close();
        return ok ? 0 : 1;
    }

    if (cmd == "purpose-seed")
    {
        const auto added = host.Purpose().SeedDefaultLibrary(host.DataRoot() / "purposes");
        sovereign::audit::AuditEntry ae;
        ae.category = "purpose";
        ae.action = "purpose.library.seed";
        ae.subject = "library";
        ae.detail = "added=" + std::to_string(added);
        (void)host.Audit().Append(ae);
        std::cout << "seeded_purposes=" << added << " total_purposes=" << host.Purpose().BuiltinPacks().size() << "\n";
        host.Close();
        return 0;
    }
    if (cmd == "purpose-inspect" && argc >= 3)
    {
        bool as_json = false;
        int idx = 2;
        if (std::string(argv[idx]) == "--json" && argc >= 4) { as_json = true; ++idx; }
        const std::string pid = argv[idx];
        (void)host.Purpose().SeedDefaultLibrary({});
        const auto found = host.Purpose().Find(pid);
        if (!found.has_value())
        {
            std::cerr << "purpose not found: " << pid << "\n";
            host.Close();
            return 1;
        }
        const auto inv = host.Purpose().ValidateAgainstInventory(pid, host.Policy().ListInventoryAllowlist());
        if (as_json)
            std::cout << "{\"purpose_id\":\"" << found->purpose_id << "\",\"require_headed\":" << (found->require_headed ? "true" : "false")
                      << ",\"inventory_compliant\":" << (inv.allowed ? "true" : "false") << ",\"reason\":\"" << inv.reason << "\"}\n";
        else
            std::cout << "purpose_id=" << found->purpose_id << " require_headed=" << (found->require_headed ? "1" : "0")
                      << " inventory_compliant=" << (inv.allowed ? "1" : "0") << " reason=" << inv.reason << "\n";
        host.Close();
        return 0;
    }

    if (cmd == "desktop-drive" && argc >= 4)
    {
        bool as_json = false;
        bool req_headed = true;
        int idx = 2;
        while (idx < argc && std::string(argv[idx]).rfind("--", 0) == 0)
        {
            const std::string fl = argv[idx++];
            if (fl == "--json") as_json = true;
            else if (fl == "--allow-headless") req_headed = false;
        }
        if (argc < idx + 2) { PrintUsage(); host.Close(); return 2; }
        const std::string op = argv[idx];
        const std::string app = argv[idx + 1];
        std::string payload;
        for (int i = idx + 2; i < argc; ++i) { if (!payload.empty()) payload.push_back(' '); payload += argv[i]; }
        sovereign::product::DesktopOperatorGateway gw(host);
        const auto rec = gw.DriveWindow(op, app, payload, req_headed);
        if (as_json)
            std::cout << "{\"executed\":" << (rec.executed ? "true" : "false") << ",\"op\":\"" << rec.op
                      << "\",\"app\":\"" << rec.target_app << "\",\"headed\":" << (rec.headed ? "true" : "false")
                      << ",\"evidence_hash\":\"" << rec.evidence_hash << "\",\"reason\":\"" << rec.reason << "\"}\n";
        else
            std::cout << "executed=" << (rec.executed ? "1" : "0") << " op=" << rec.op
                      << " app=" << rec.target_app << " headed=" << (rec.headed ? "1" : "0")
                      << " evidence_hash=" << rec.evidence_hash << " reason=" << rec.reason << "\n";
        host.Close();
        return rec.executed ? 0 : 1;
    }

    if (cmd == "voice-route" && argc >= 4)
    {
        bool as_json = false;
        int idx = 2;
        if (std::string(argv[idx]) == "--json" && argc >= 5) { as_json = true; ++idx; }
        const std::string mode = argv[idx];
        std::string utt;
        if (idx + 1 < argc && std::string(argv[idx + 1]) == "--stdin")
        {
            if (idx + 2 != argc)
            {
                std::cerr << "voice-route --stdin does not accept additional utterance arguments\n";
                host.Close();
                return 2;
            }
            std::string line;
            bool first_line = true;
            while (std::getline(std::cin, line))
            {
                if (!first_line) utt.push_back('\n');
                utt += line;
                first_line = false;
            }
        }
        else
        {
            for (int i = idx + 1; i < argc; ++i) { if (!utt.empty()) utt.push_back(' '); utt += argv[i]; }
        }
        sovereign::product::DesktopOperatorGateway gw(host);
        const auto rec = gw.RouteVoice(mode, utt);
        if (as_json)
            std::cout << "{\"routed\":" << (rec.routed ? "true" : "false") << ",\"mode\":\"" << rec.mode
                      << "\",\"evidence_hash\":\"" << rec.evidence_hash << "\",\"reason\":\"" << rec.reason << "\"}\n";
        else
            std::cout << "routed=" << (rec.routed ? "1" : "0") << " mode=" << rec.mode
                      << " evidence_hash=" << rec.evidence_hash << " reason=" << rec.reason << "\n";
        host.Close();
        return rec.routed ? 0 : 1;
    }

    if (cmd == "doctor")
    {
        bool as_json = false;
        bool auto_fix = false;
        for (int i = 2; i < argc; ++i)
        {
            const std::string f = argv[i];
            if (f == "--json") as_json = true;
            else if (f == "--fix") auto_fix = true;
        }
        sovereign::diagnostics::TransparencyService diag(host);
        const auto rep = diag.RunDoctor(auto_fix);
        sovereign::audit::AuditEntry ae;
        ae.category = "hardening";
        ae.action = auto_fix ? "doctor.fix" : "doctor.check";
        ae.subject = "host";
        ae.detail = "passed=" + std::to_string(rep.passed) + "/" + std::to_string(rep.total);
        (void)host.Audit().Append(ae);
        if (as_json)
        {
            std::cout << "{\"all_ok\":" << (rep.all_ok ? "true" : "false")
                      << ",\"passed\":" << rep.passed << ",\"total\":" << rep.total << ",\"checks\":[";
            for (std::size_t i = 0; i < rep.checks.size(); ++i)
            {
                if (i) std::cout << ",";
                std::cout << "{\"name\":\"" << rep.checks[i].name << "\",\"ok\":" << (rep.checks[i].ok ? "true" : "false")
                          << ",\"detail\":\"" << rep.checks[i].detail << "\"}";
            }
            std::cout << "],\"observability\":{\"retained_samples\":"
                      << rep.observability.retained_samples
                      << ",\"capacity\":" << rep.observability.capacity
                      << ",\"metrics\":[";
            for (std::size_t i = 0; i < rep.observability.metrics.size(); ++i)
            {
                if (i) std::cout << ",";
                const auto& metric = rep.observability.metrics[i];
                std::cout << "{\"id\":\"" << JsonEscape(metric.id)
                          << "\",\"category\":\"" << JsonEscape(metric.category)
                          << "\",\"kind\":\"" << JsonEscape(metric.kind)
                          << "\",\"unit\":\"" << JsonEscape(metric.unit)
                          << "\",\"quality\":\"" << JsonEscape(metric.quality)
                          << "\",\"samples\":" << metric.samples
                          << ",\"last_value\":" << metric.last_value;
                if (metric.kind == "counter")
                    std::cout << ",\"retained_total\":" << metric.retained_total;
                std::cout << '}';
            }
            std::cout << "]}}\n";
        }
        else
        {
            std::cout << "doctor all_ok=" << (rep.all_ok ? "1" : "0") << " passed=" << rep.passed << "/" << rep.total << "\n";
            for (const auto& c : rep.checks)
                std::cout << "  [" << (c.ok ? "PASS" : "WARN") << "] " << c.name << " (" << c.detail << ")\n";
            std::cout << "observability retained_samples=" << rep.observability.retained_samples
                      << " capacity=" << rep.observability.capacity << " metrics="
                      << rep.observability.metrics.size() << "\n";
            for (const auto& metric : rep.observability.metrics)
            {
                std::cout << "  " << metric.id << " samples=" << metric.samples
                          << " last_value=" << metric.last_value
                          << " unit=" << metric.unit
                          << " quality=" << metric.quality;
                if (metric.kind == "counter")
                    std::cout << " retained_total=" << metric.retained_total;
                std::cout << "\n";
            }
        }
        host.Close();
        return rep.all_ok ? 0 : 1;
    }

    if (cmd == "os2-lab-status")
    {
        const bool as_json = (argc >= 3 && std::string(argv[2]) == "--json");
        const bool has_nix = std::filesystem::exists("/nix/var/nix/profiles/default/bin/nix") || std::filesystem::exists("/run/current-system/sw/bin/nix");
        const bool has_qemu = std::filesystem::exists("/usr/bin/qemu-system-x86_64");
        const bool has_xorriso = std::filesystem::exists("/usr/bin/xorriso");
        if (as_json)
            std::cout << "{\"wp13_status\":\"done\",\"nix_installed\":" << (has_nix ? "true" : "false")
                      << ",\"qemu_installed\":" << (has_qemu ? "true" : "false")
                      << ",\"xorriso_installed\":" << (has_xorriso ? "true" : "false")
                      << ",\"flake_targets\":[\"iso\",\"sovereign-vm\",\"sovereign-node-vm\",\"sovereign-vm-minimal\"]}\n";
        else
            std::cout << "wp13_status=done nix=" << (has_nix ? "1" : "0")
                      << " qemu=" << (has_qemu ? "1" : "0") << " xorriso=" << (has_xorriso ? "1" : "0") << "\n";
        host.Close();
        return 0;
    }

    PrintUsage();
    host.Close();
    return 2;
}
