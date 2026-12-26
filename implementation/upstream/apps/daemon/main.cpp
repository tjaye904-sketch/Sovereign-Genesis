// sovereign-daemon — Phase II OS runtime: ServiceOrchestrator + agent loop.

#include "service_orchestrator.hpp"
#include "runtime_provider_bootstrap.hpp"
#include "runtime_provider_activation.hpp"
#include "runtime_provider_control_socket.hpp"
#include "mission_control_control.hpp"
#include "presence_chat_service.hpp"
#include "sovereign_host.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
std::atomic<bool> g_run{true};

void OnSignal(int)
{
    g_run = false;
}

std::filesystem::path DefaultDataRoot()
{
    if (const char* root = std::getenv("SOVEREIGN_DATA_ROOT");
        root && root[0])
        return root;
    if (const char* home = std::getenv("HOME"); home && home[0])
        return std::filesystem::path(home) / ".local" / "share" / "sovereign";
    return std::filesystem::temp_directory_path() / "sovereign";
}

const char* StateName(sovereign::os_runtime::ServiceState s)
{
    using sovereign::os_runtime::ServiceState;
    switch (s)
    {
    case ServiceState::Stopped:
        return "stopped";
    case ServiceState::Starting:
        return "starting";
    case ServiceState::Running:
        return "running";
    case ServiceState::Degraded:
        return "degraded";
    case ServiceState::Failed:
        return "failed";
    case ServiceState::Stopping:
        return "stopping";
    }
    return "unknown";
}
} // namespace

int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "--initialize-runtime-provider-state")
    {
        const char* configured_root = std::getenv("SOVEREIGN_DATA_ROOT");
        if (configured_root == nullptr || configured_root[0] == '\0')
        {
            std::cerr << "runtime provider state initialization requires SOVEREIGN_DATA_ROOT\n";
            return 2;
        }
        std::string initialization_error;
        if (!sovereign::daemon::InitializeRuntimeProviderState(
                std::filesystem::path(configured_root), initialization_error))
        {
            std::cerr << "runtime provider state initialization failed: "
                      << initialization_error << '\n';
            return 1;
        }
        std::cout << "runtime provider empty durable state initialized; Owner enrollment required\n";
        return 0;
    }
    if (argc >= 2 &&
        (std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h"))
    {
        std::cout
            << "sovereign-daemon [tick_seconds]\n"
            << "  Phase II orchestrator + agent loop. SIGINT/SIGTERM to stop.\n"
            << "  Env: SOVEREIGN_DATA_ROOT, SOVEREIGN_SOURCE_ROOT, OLLAMA_HOST, SOVEREIGN_OLLAMA_MODEL\n"
            << "       SOVEREIGN_RUNTIME_PROVIDER_BOOTSTRAP=1 enables provider preflight and Owner-gated activation socket\n"
            << "       SOVEREIGN_RUNTIME_PROVIDER_CATALOG selects the reviewed TSV catalog\n"
            << "       SOVEREIGN_RUNTIME_PROVIDER_SOCKET selects the Owner-only activation socket\n"
            << "       SOVEREIGN_OWNER_FACE_VERIFICATION=1 enables local face model/template loading; camera capture remains portal-controlled\n"
            << "       SOVEREIGN_OWNER_TRUSTED_DEVICE_VERIFICATION=1 enables the independent Ed25519 device registry/provider\n";
        return 0;
    }
    std::uint64_t tick_seconds = 60;
    if (argc >= 2)
        tick_seconds = std::stoull(argv[1]);
    if (tick_seconds < 1)
        tick_seconds = 1;

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    sovereign::product::HostConfig cfg;
    uid_t face_allowed_uid = static_cast<uid_t>(-1);
    uid_t trusted_device_allowed_uid = static_cast<uid_t>(-1);
    cfg.data_root = DefaultDataRoot();
    if (const char* source = std::getenv("SOVEREIGN_SOURCE_ROOT"); source && source[0])
        cfg.source_root = source;
    if (const char* o = std::getenv("OLLAMA_HOST"); o && o[0])
        cfg.ollama_base = o;
    if (const char* m = std::getenv("SOVEREIGN_OLLAMA_MODEL"); m && m[0])
        cfg.default_model = m;

    if (const char* enabled = std::getenv("SOVEREIGN_OWNER_FACE_VERIFICATION");
        enabled != nullptr && enabled[0] != '\0')
    {
        if (std::string(enabled) != "1")
        {
            std::cerr << "daemon: SOVEREIGN_OWNER_FACE_VERIFICATION must be 1 when set\n";
            return 2;
        }
        cfg.owner_face_verification_enabled = true;
        const char* allowed_uid_text = std::getenv("SOVEREIGN_OWNER_FACE_ALLOWED_UID");
        if (allowed_uid_text == nullptr || allowed_uid_text[0] == '\0')
        {
            std::cerr << "daemon: owner face desktop UID is not configured" << std::endl;
            return 2;
        }
        try
        {
            std::size_t consumed = 0;
            const std::string value(allowed_uid_text);
            const auto parsed = std::stoull(value, &consumed, 10);
            if (consumed != value.size() || parsed > std::numeric_limits<uid_t>::max())
                throw std::invalid_argument("uid");
            face_allowed_uid = static_cast<uid_t>(parsed);
        }
        catch (...)
        {
            std::cerr << "daemon: invalid owner face desktop UID" << std::endl;
            return 2;
        }

        const char* credentials_directory = std::getenv("CREDENTIALS_DIRECTORY");
        const char* configured_key = std::getenv("SOVEREIGN_FACE_TEMPLATE_KEY_FILE");
        if (configured_key != nullptr && configured_key[0] != '\0')
        {
            std::string key_path(configured_key);
            if (key_path.starts_with("%d/"))
            {
                if (credentials_directory == nullptr || credentials_directory[0] == '\0')
                {
                    std::cerr << "daemon: face template key credential directory unavailable\n";
                    return 2;
                }
                key_path = (std::filesystem::path(credentials_directory) /
                    key_path.substr(3)).string();
            }
            cfg.owner_face_template_key_file = key_path;
        }
        else if (credentials_directory != nullptr && credentials_directory[0] != '\0')
        {
            cfg.owner_face_template_key_file =
                std::filesystem::path(credentials_directory) / "owner-face-template-key";
        }

        if (const char* model = std::getenv("SOVEREIGN_FACE_YUNET_MODEL");
            model != nullptr && model[0] != '\0')
            cfg.owner_face_yunet_model = model;
        if (const char* model = std::getenv("SOVEREIGN_FACE_SFACE_MODEL");
            model != nullptr && model[0] != '\0')
            cfg.owner_face_sface_model = model;
        if (const char* threshold = std::getenv("SOVEREIGN_FACE_MINIMUM_COSINE_SIMILARITY");
            threshold != nullptr && threshold[0] != '\0')
        {
            try
            {
                std::size_t consumed = 0;
                const std::string value(threshold);
                cfg.owner_face_minimum_cosine_similarity = std::stod(value, &consumed);
                if (consumed != value.size() ||
                    !std::isfinite(cfg.owner_face_minimum_cosine_similarity) ||
                    cfg.owner_face_minimum_cosine_similarity < 0.0 ||
                    cfg.owner_face_minimum_cosine_similarity > 1.0)
                    throw std::invalid_argument("range");
            }
            catch (...)
            {
                std::cerr << "daemon: invalid face similarity threshold\n";
                return 2;
            }
        }
        if (const char* qualified = std::getenv("SOVEREIGN_FACE_THRESHOLD_QUALIFIED");
            qualified != nullptr && qualified[0] != '\0')
        {
            if (std::string(qualified) != "0" && std::string(qualified) != "1")
            {
                std::cerr << "daemon: SOVEREIGN_FACE_THRESHOLD_QUALIFIED must be 0 or 1\n";
                return 2;
            }
            cfg.owner_face_similarity_threshold_qualified = std::string(qualified) == "1";
        }
        if (cfg.owner_face_template_key_file.empty() ||
            cfg.owner_face_yunet_model.empty() || cfg.owner_face_sface_model.empty())
        {
            std::cerr << "daemon: opt-in face verification requires a systemd credential and both pinned model paths\n";
            return 2;
        }
    }

    if (const char* enabled = std::getenv("SOVEREIGN_OWNER_TRUSTED_DEVICE_VERIFICATION");
        enabled != nullptr && enabled[0] != '\0')
    {
        if (std::string(enabled) != "1")
        {
            std::cerr << "daemon: SOVEREIGN_OWNER_TRUSTED_DEVICE_VERIFICATION must be 1 when set\n";
            return 2;
        }
        cfg.owner_trusted_device_verification_enabled = true;
        const char* allowed_uid_text =
            std::getenv("SOVEREIGN_OWNER_TRUSTED_DEVICE_ALLOWED_UID");
        if (allowed_uid_text == nullptr || allowed_uid_text[0] == '\0')
        {
            std::cerr << "daemon: trusted-device desktop UID is not configured" << std::endl;
            return 2;
        }
        try
        {
            std::size_t consumed = 0;
            const std::string value(allowed_uid_text);
            const auto parsed = std::stoull(value, &consumed, 10);
            if (consumed != value.size() ||
                parsed > std::numeric_limits<uid_t>::max() ||
                parsed < 1000 || parsed == ::geteuid())
                throw std::invalid_argument("uid");
            trusted_device_allowed_uid = static_cast<uid_t>(parsed);
        }
        catch (...)
        {
            std::cerr << "daemon: invalid trusted-device desktop UID" << std::endl;
            return 2;
        }
    }

    // Startup qualification is read-only. The daemon opens an activation
    // control socket only when the durable stores, protected credential and
    // reviewed catalog pass preflight. No provider is activated at startup.
    bool runtime_bootstrap_ready = false;
    std::filesystem::path runtime_catalog = "/etc/sovereign/workspace-catalog.tsv";
    if (const char* configured_catalog = std::getenv("SOVEREIGN_RUNTIME_PROVIDER_CATALOG");
        configured_catalog && configured_catalog[0])
        runtime_catalog = configured_catalog;
    std::filesystem::path runtime_credential;
    if (const char* enabled = std::getenv("SOVEREIGN_RUNTIME_PROVIDER_BOOTSTRAP");
        enabled && std::string(enabled) == "1")
    {
        if (const char* credential_dir = std::getenv("CREDENTIALS_DIRECTORY");
            credential_dir && credential_dir[0])
            runtime_credential = std::filesystem::path(credential_dir) / "provider-signing-key";
        const auto qualification = sovereign::daemon::QualifyRuntimeProviderAtStartup(
            cfg.data_root, runtime_credential, runtime_catalog);
        runtime_bootstrap_ready = qualification.ready;
        if (qualification.ready)
            std::cout << "daemon: provider control plane ready; Owner key enrollment, descriptor pinning, and explicit activation approval required"
                      << " workspaces=" << qualification.workspace_count << std::endl;
        else
            std::cerr << "daemon: hybrid provider remains inactive; bootstrap blocked state="
                      << static_cast<int>(qualification.state)
                      << " detail=" << qualification.detail << std::endl;
    }

    std::optional<sovereign::daemon::RuntimeProviderActivationResources> runtime_resources;
    sovereign::product::SovereignHost host(cfg);
    sovereign::os_runtime::ServiceOrchestrator orch;

    {
        sovereign::os_runtime::ServiceSpec s;
        s.name = "host";
        s.restart = sovereign::os_runtime::RestartPolicy::OnFailure;
        s.max_restarts = 3;
        s.start = [&] {
            if (!host.Open())
            {
                std::cerr << "daemon: host open failed at " << cfg.data_root
                          << '\n';
                return false;
            }
            if (host.OwnerFaceVerificationReady())
                std::cout << "daemon: local face matcher/template provider ready; similarity_threshold_qualified="
                          << (cfg.owner_face_similarity_threshold_qualified ? "1" : "0")
                          << "; camera_capture=portal_only" << std::endl;
            if (host.OwnerTrustedDeviceVerificationReady())
                std::cout << "daemon: independent trusted-device Owner provider ready; signature=ed25519; private_key_storage=device_owned"
                          << std::endl;
            if (runtime_bootstrap_ready)
            {
                std::string resource_error;
                auto resources = sovereign::daemon::LoadRuntimeProviderActivationResources(
                    cfg.data_root, runtime_catalog, resource_error);
                if (!resources ||
                    !host.ConfigureWorkspaceRuntimeTrustStore(resources->trust_store))
                {
                    std::cerr << "daemon: runtime activation control unavailable detail="
                              << (resource_error.empty() ? "core_trust_store_configuration_failed" : resource_error)
                              << std::endl;
                }
                else
                {
                    runtime_resources = std::move(*resources);
                }
            }
            return true;
        };
        s.stop = [&] { host.Close(); };
        s.health = [&] { return host.IsOpen(); };
        orch.Register(std::move(s));
    }
    {
        sovereign::os_runtime::ServiceSpec s;
        s.name = "agent-tick";
        s.after = {"host"};
        s.restart = sovereign::os_runtime::RestartPolicy::OnFailure;
        s.max_restarts = 10;
        s.start = [&] { return host.IsOpen(); };
        s.stop = [] {};
        s.health = [&] { return host.IsOpen(); };
        orch.Register(std::move(s));
    }
    {
        sovereign::os_runtime::ServiceSpec s;
        s.name = "audit-heartbeat";
        s.after = {"host"};
        s.restart = sovereign::os_runtime::RestartPolicy::OnFailure;
        s.start = [&] {
            if (!host.IsOpen())
                return false;
            sovereign::audit::AuditEntry e;
            e.category = "daemon";
            e.action = "start";
            e.detail = "orchestrator online";
            return host.Audit().Append(e).Ok();
        };
        s.stop = [&] {
            sovereign::audit::AuditEntry e;
            e.category = "daemon";
            e.action = "stop";
            e.detail = "orchestrator offline";
            static_cast<void>(host.Audit().Append(e));
        };
        s.health = [&] { return host.IsOpen(); };
        orch.Register(std::move(s));
    }

    if (!orch.StartAll())
    {
        std::cerr << "daemon: orchestrator StartAll failed\n";
        for (const auto& st : orch.List())
            std::cerr << "  " << st.name << " " << StateName(st.state) << " "
                      << st.last_error << '\n';
        orch.StopAll();
        return 1;
    }

    sovereign::daemon::RuntimeProviderControlSocket runtime_control_socket;
    if (runtime_resources)
    {
        std::filesystem::path socket_path = "/run/sovereign/runtime-provider.sock";
        if (const char* configured_socket = std::getenv("SOVEREIGN_RUNTIME_PROVIDER_SOCKET");
            configured_socket && configured_socket[0])
            socket_path = configured_socket;
        std::string socket_error;
        if (!runtime_control_socket.Open(socket_path,
                [&](const std::string& request, uid_t uid, gid_t gid) {
                    return sovereign::daemon::HandleRuntimeProviderControlRequest(
                        request, uid, gid, host, *runtime_resources);
                }, socket_error))
        {
            std::cerr << "daemon: runtime activation socket unavailable detail="
                      << socket_error << std::endl;
        }
        else
        {
            std::cout << "daemon: Owner-gated runtime activation socket ready path="
                      << socket_path << std::endl;
        }
    }

    sovereign::daemon::PresenceChatService presence_chat_service(host);
    sovereign::daemon::RuntimeProviderControlSocket mission_control_socket;
    std::filesystem::path mission_control_socket_path = "/run/sovereign/mission-control.sock";
    if (const char* configured_socket = std::getenv("SOVEREIGN_MISSION_CONTROL_SOCKET");
        configured_socket && configured_socket[0])
        mission_control_socket_path = configured_socket;
    std::string mission_control_socket_error;
    auto mission_control_handler = [&](const std::string& request, uid_t uid, gid_t gid) {
        if (request.rfind("owner-face-", 0) == 0)
            return std::string(R"({"ok":false,"error":"owner_face_helper_channel_required"})");
        return sovereign::daemon::HandleMissionControlControlRequest(
            request, uid, gid, host, &presence_chat_service,
            face_allowed_uid, trusted_device_allowed_uid);
    };
    const bool mission_control_socket_open = mission_control_socket.Open(
        mission_control_socket_path, mission_control_handler, mission_control_socket_error,
        cfg.owner_face_verification_enabled ? 0660 : 0600,
        cfg.owner_face_verification_enabled ? "sovereign-presence-control" : "",
        static_cast<uid_t>(-1), 4096);

    sovereign::daemon::RuntimeProviderControlSocket owner_face_socket;
    if (cfg.owner_face_verification_enabled)
    {
        std::filesystem::path owner_face_socket_path = "/run/sovereign/owner-face.sock";
        if (const char* configured_socket = std::getenv("SOVEREIGN_OWNER_FACE_SOCKET");
            configured_socket != nullptr && configured_socket[0] != '\0')
            owner_face_socket_path = configured_socket;
        auto owner_face_handler = [&](const std::string& request, uid_t uid, gid_t gid) {
            if (request.rfind("owner-face-", 0) != 0)
                return std::string(R"({"ok":false,"error":"owner_face_operation_required"})");
            return sovereign::daemon::HandleMissionControlControlRequest(
                request, uid, gid, host, &presence_chat_service,
                face_allowed_uid, trusted_device_allowed_uid);
        };
        std::string owner_face_socket_error;
        if (!owner_face_socket.Open(owner_face_socket_path, owner_face_handler,
                owner_face_socket_error, 0660, "sovereign-camera",
                face_allowed_uid, 10 * 1024 * 1024))
            std::cerr << "daemon: Owner face helper IPC unavailable detail="
                      << owner_face_socket_error << std::endl;
        else
            std::cout << "daemon: Owner face helper IPC ready path="
                      << owner_face_socket_path << std::endl;
    }
    if (!mission_control_socket_open)
    {
        std::cerr << "daemon: Mission Control IPC unavailable detail="
                  << mission_control_socket_error << std::endl;
    }
    else
    {
        std::cout << "daemon: Mission Control IPC ready path="
                  << mission_control_socket_path << std::endl;
    }

    sovereign::daemon::RuntimeProviderControlSocket trusted_device_socket;
    if (cfg.owner_trusted_device_verification_enabled)
    {
        std::filesystem::path trusted_device_socket_path =
            "/run/sovereign-owner-trusted-device/owner.sock";
        if (const char* configured = std::getenv("SOVEREIGN_OWNER_TRUSTED_DEVICE_SOCKET");
            configured && configured[0])
            trusted_device_socket_path = configured;
        std::string trusted_device_socket_error;
        if (!trusted_device_socket.Open(
                trusted_device_socket_path, mission_control_handler,
                trusted_device_socket_error, 0660,
                "sovereign-owner-verification",
                trusted_device_allowed_uid, 8192))
        {
            std::cerr << "daemon: trusted-device IPC unavailable detail="
                      << trusted_device_socket_error << std::endl;
            return 2;
        }
        std::cout << "daemon: trusted-device Owner IPC ready path="
                  << trusted_device_socket_path << std::endl;
    }

    std::cout << "sovereign-daemon started data_root=" << cfg.data_root
              << " tick_s=" << tick_seconds << " orchestrator=on" << std::endl;
    for (const auto& st : orch.List())
        std::cout << "  service " << st.name << "=" << StateName(st.state)
                  << std::endl;

    while (g_run)
    {
        using namespace std::chrono;
        const auto now = static_cast<std::uint64_t>(
            duration_cast<seconds>(system_clock::now().time_since_epoch())
                .count());
        orch.WatchdogTick();
        if (!host.IsOpen())
        {
            std::this_thread::sleep_for(std::chrono::seconds(tick_seconds));
            continue;
        }
        auto due = host.Agent().Due(now);
        if (due.Ok())
        {
            for (const auto& j : due.value)
            {
                if (j.kind == sovereign::agent::JobKind::BriefSnapshot ||
                    j.kind == sovereign::agent::JobKind::MemoryDigest)
                {
                    auto brief = host.Briefing().Build();
                    sovereign::memory::MemoryRecord rec;
                    rec.tags = {"agent", "brief", j.name, "daemon"};
                    rec.body = brief.rendered_text;
                    auto app = host.Memory().Append(rec);
                    if (app.Ok())
                    {
                        std::cout << "daemon: ran " << j.name << " at " << now
                                  << std::endl;
                    }
                }
                static_cast<void>(host.Agent().MarkRun(j.id, now));
            }
        }
        for (std::uint64_t i = 0; i < tick_seconds * 10 && g_run; ++i)
        {
            runtime_control_socket.PollOnce();
            mission_control_socket.PollOnce();
            owner_face_socket.PollOnce();
            trusted_device_socket.PollOnce();
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    trusted_device_socket.Close();
    owner_face_socket.Close();
    mission_control_socket.Close();
    runtime_control_socket.Close();
    orch.StopAll();
    std::cout << "sovereign-daemon stopped" << std::endl;
    return 0;
}
