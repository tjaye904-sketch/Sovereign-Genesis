#include <libportal/portal.h>
#include <libportal/portal-helpers.h>

#include <gst/app/gstappsink.h>
#include <gst/gst.h>

#include <openssl/crypto.h>

#include "visual_activity_detector.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{
constexpr std::uint32_t kFrameWidth = 320;
constexpr std::uint32_t kFrameHeight = 240;
constexpr std::uint32_t kFrameChannels = 3;
constexpr std::size_t kFrameBytes =
    static_cast<std::size_t>(kFrameWidth) * kFrameHeight * kFrameChannels;
constexpr std::size_t kMaximumProofBytes = 5 * 1024 * 1024;
volatile std::sig_atomic_t g_stop_requested = 0;

void RequestStop(int signal_number)
{
    static_cast<void>(signal_number);
    g_stop_requested = 1;
}

struct CameraAccessResult
{
    GMainLoop* loop = nullptr;
    GCancellable* cancellable = nullptr;
    guint stop_watch_id = 0;
    bool granted = false;
    GError* error = nullptr;
};

gboolean CancelCameraAccessOnStop(gpointer user_data)
{
    auto* state = static_cast<CameraAccessResult*>(user_data);
    if (g_stop_requested == 0)
        return G_SOURCE_CONTINUE;
    if (state->cancellable != nullptr)
        g_cancellable_cancel(state->cancellable);
    state->stop_watch_id = 0;
    return G_SOURCE_REMOVE;
}

struct SensitiveStringWiper
{
    std::string& value;
    ~SensitiveStringWiper()
    {
        if (!value.empty())
            OPENSSL_cleanse(value.data(), value.size());
    }
};

struct SensitiveByteVectorWiper
{
    std::vector<std::uint8_t>& value;
    ~SensitiveByteVectorWiper()
    {
        if (!value.empty())
            OPENSSL_cleanse(value.data(), value.size());
    }
};

struct CameraPortalSession
{
    XdpPortal* portal{nullptr};
    int remote_fd{-1};
    bool active_indicator{false};

    ~CameraPortalSession()
    {
        if (remote_fd >= 0)
        {
            ::close(remote_fd);
            if (active_indicator)
                std::cerr << "CAMERA_STOPPED" << std::endl;
        }
        if (portal != nullptr)
            g_object_unref(portal);
    }
};

void OnCameraAccessFinished(GObject* source, GAsyncResult* result, gpointer user_data)
{
    auto* state = static_cast<CameraAccessResult*>(user_data);
    state->granted = xdp_portal_access_camera_finish(
        XDP_PORTAL(source), result, &state->error);
    g_main_loop_quit(state->loop);
}

bool RequestCameraAccess(XdpPortal* portal)
{
    if (g_stop_requested != 0)
        return false;

    CameraAccessResult state;
    state.loop = g_main_loop_new(nullptr, FALSE);
    state.cancellable = g_cancellable_new();
    state.stop_watch_id = g_timeout_add(
        50, CancelCameraAccessOnStop, &state);
    if (state.stop_watch_id == 0)
    {
        g_object_unref(state.cancellable);
        g_main_loop_unref(state.loop);
        return false;
    }
    xdp_portal_access_camera(
        portal, nullptr, XDP_CAMERA_FLAG_NONE, state.cancellable,
        OnCameraAccessFinished, &state);
    g_main_loop_run(state.loop);
    if (state.stop_watch_id != 0)
        g_source_remove(state.stop_watch_id);
    g_object_unref(state.cancellable);
    g_main_loop_unref(state.loop);

    if (state.error != nullptr)
    {
        if (g_stop_requested == 0)
            std::cerr << "Camera portal request failed: " << state.error->message << "\n";
        g_error_free(state.error);
    }
    return state.granted && g_stop_requested == 0;
}

bool RequestCameraPermission(CameraPortalSession& camera)
{
    if (g_stop_requested != 0)
        return false;
    GError* error = nullptr;
    camera.portal = xdp_portal_initable_new(&error);
    if (camera.portal == nullptr)
    {
        std::cerr << "Desktop camera portal is unavailable: "
                  << (error ? error->message : "unknown error") << "\n";
        if (error) g_error_free(error);
        return false;
    }
    if (!xdp_portal_is_camera_present(camera.portal))
    {
        std::cerr << "No camera is available through the desktop portal.\n";
        return false;
    }

    if (g_stop_requested != 0)
        return false;
    std::cerr << "CAMERA_PERMISSION_REQUESTED — approve or deny in the desktop portal.\n";
    if (!RequestCameraAccess(camera.portal))
    {
        if (g_stop_requested == 0)
            std::cerr << "Camera access was not granted.\n";
        return false;
    }
    return g_stop_requested == 0;
}

bool OpenCameraRemote(CameraPortalSession& camera)
{
    if (camera.portal == nullptr || camera.remote_fd >= 0 || g_stop_requested != 0)
        return false;
    camera.remote_fd = xdp_portal_open_pipewire_remote_for_camera(camera.portal);
    if (camera.remote_fd < 0)
    {
        std::cerr << "Camera portal did not provide a PipeWire remote.\n";
        return false;
    }
    camera.active_indicator = true;
    std::cerr << "CAMERA_ACTIVE — raw frames are transient; Ctrl+C or process stop closes capture." << std::endl;
    return true;
}

bool OpenCameraPortal(CameraPortalSession& camera)
{
    return RequestCameraPermission(camera) && OpenCameraRemote(camera);
}

bool SendAll(int fd, std::string_view bytes)
{
    std::size_t offset = 0;
    while (offset < bytes.size())
    {
        const auto sent = ::send(fd, bytes.data() + offset, bytes.size() - offset, MSG_NOSIGNAL);
        if (sent < 0 && errno == EINTR)
            continue;
        if (sent <= 0)
            return false;
        offset += static_cast<std::size_t>(sent);
    }
    return true;
}

std::optional<int> OwnerSessionOutputFd()
{
    const char* configured = std::getenv("SOVEREIGN_OWNER_SESSION_FD");
    if (configured == nullptr || configured[0] == '\0')
    {
        std::cerr << "Face verification requires a private inherited pipe in SOVEREIGN_OWNER_SESSION_FD; Owner session tokens are never printed.\n";
        return std::nullopt;
    }

    const std::string descriptor_text(configured);
    static_cast<void>(::unsetenv("SOVEREIGN_OWNER_SESSION_FD"));
    int descriptor = -1;
    const auto parsed = std::from_chars(
        descriptor_text.data(), descriptor_text.data() + descriptor_text.size(), descriptor);
    if (parsed.ec != std::errc{} ||
        parsed.ptr != descriptor_text.data() + descriptor_text.size() ||
        descriptor < 3)
    {
        std::cerr << "Owner session output descriptor is invalid.\n";
        return std::nullopt;
    }

    struct stat status {};
    const int flags = ::fcntl(descriptor, F_GETFL);
    if (::fstat(descriptor, &status) != 0 || !S_ISFIFO(status.st_mode) ||
        flags < 0 || (flags & O_ACCMODE) != O_WRONLY || ::isatty(descriptor))
    {
        std::cerr << "Owner session output must be an inherited write-only pipe, never a terminal or regular file.\n";
        return std::nullopt;
    }
    return descriptor;
}

bool WriteOwnerSession(int descriptor, std::string_view session_id)
{
    std::string frame(session_id);
    frame.push_back('\n');
    std::size_t offset = 0;
    while (offset < frame.size())
    {
        const auto written = ::write(descriptor, frame.data() + offset, frame.size() - offset);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
        {
            OPENSSL_cleanse(frame.data(), frame.size());
            std::cerr << "Private Owner session handoff pipe could not accept the token.\n";
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    OPENSSL_cleanse(frame.data(), frame.size());
    return true;
}

std::optional<std::string> SendMissionControlRequest(std::string request)
{
    SensitiveStringWiper request_wiper{request};
    const bool owner_face_request = request.rfind("owner-face-", 0) == 0;
    const char* configured = std::getenv(owner_face_request
        ? "SOVEREIGN_OWNER_FACE_SOCKET" : "SOVEREIGN_MISSION_CONTROL_SOCKET");
    const std::string socket_path = configured && configured[0]
        ? configured
        : (owner_face_request ? "/run/sovereign/owner-face.sock"
                              : "/run/sovereign/mission-control.sock");
    if (socket_path.size() >= sizeof(sockaddr_un{}.sun_path))
    {
        std::cerr << "Mission Control socket path is too long.\n";
        return std::nullopt;
    }

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
    {
        std::cerr << "Unable to create Mission Control client socket.\n";
        return std::nullopt;
    }
    timeval timeout{15, 0};
    static_cast<void>(::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
    static_cast<void>(::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)));

    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, socket_path.c_str(), socket_path.size() + 1);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
    {
        std::cerr << "Mission Control IPC is unavailable or access was denied: "
                  << std::strerror(errno) << "\n";
        ::close(fd);
        return std::nullopt;
    }

    request.push_back('\n');
    const bool sent = SendAll(fd, request);
    if (!request.empty())
        OPENSSL_cleanse(request.data(), request.size());
    if (!sent)
    {
        std::cerr << "Mission Control request could not be sent.\n";
        ::close(fd);
        return std::nullopt;
    }
    static_cast<void>(::shutdown(fd, SHUT_WR));

    std::string response;
    std::array<char, 4096> buffer{};
    bool complete = false;
    while (response.size() < 4096)
    {
        const auto received = ::recv(fd, buffer.data(), buffer.size(), 0);
        if (received < 0 && errno == EINTR)
            continue;
        if (received <= 0)
            break;
        const std::string_view chunk(buffer.data(), static_cast<std::size_t>(received));
        const auto newline = chunk.find('\n');
        if (newline != std::string_view::npos)
        {
            response.append(chunk.substr(0, newline));
            complete = newline + 1 == chunk.size();
            break;
        }
        response.append(chunk);
    }
    ::close(fd);
    if (!complete || response.empty())
    {
        std::cerr << "Mission Control returned an incomplete response.\n";
        return std::nullopt;
    }
    return response;
}

bool ResponseOk(const std::string& response)
{
    return response.find("\"ok\":true") != std::string::npos;
}

struct LocalCapsResponse
{
    int status{0};
    std::string body;
};

std::optional<LocalCapsResponse> PostLocalCaps(
    std::string_view path, std::string_view body, bool allow_during_stop = false)
{
    if (!allow_during_stop && g_stop_requested != 0)
        return std::nullopt;
    const char* configured_host = std::getenv("SOVEREIGN_CAPS_HOST");
    const std::string host = configured_host && configured_host[0]
        ? configured_host : "127.0.0.1";
    if (host != "127.0.0.1")
    {
        std::cerr << "Visual presence API must use the loopback sidecar.\n";
        return std::nullopt;
    }

    unsigned int port = 8769;
    if (const char* configured_port = std::getenv("SOVEREIGN_CAPS_PORT");
        configured_port && configured_port[0])
    {
        const std::string port_text(configured_port);
        const auto parsed = std::from_chars(
            port_text.data(), port_text.data() + port_text.size(), port);
        if (parsed.ec != std::errc{} ||
            parsed.ptr != port_text.data() + port_text.size() ||
            port == 0 || port > 65535)
        {
            std::cerr << "Visual presence API port is invalid.\n";
            return std::nullopt;
        }
    }

    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return std::nullopt;
    timeval timeout{3, 0};
    static_cast<void>(::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
    static_cast<void>(::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<std::uint16_t>(port));
    if (::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) != 1 ||
        ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
    {
        ::close(fd);
        return std::nullopt;
    }

    const std::string authority = host + ":" + std::to_string(port);
    std::string request = "POST " + std::string(path) + " HTTP/1.1\r\n";
    request += "Host: " + authority + "\r\n";
    request += "Origin: http://" + authority + "\r\n";
    request += "Content-Type: application/json\r\n";
    request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    request += "Connection: close\r\n\r\n";
    request.append(body);
    const bool sent = (allow_during_stop || g_stop_requested == 0) &&
        SendAll(fd, request);
    OPENSSL_cleanse(request.data(), request.size());
    if (!sent)
    {
        ::close(fd);
        return std::nullopt;
    }
    static_cast<void>(::shutdown(fd, SHUT_WR));

    std::string wire_response;
    std::array<char, 2048> buffer{};
    while (wire_response.size() < 8192)
    {
        if (!allow_during_stop && g_stop_requested != 0)
            break;
        const auto received = ::recv(fd, buffer.data(), buffer.size(), 0);
        if (received < 0 && errno == EINTR)
            continue;
        if (received <= 0)
            break;
        wire_response.append(buffer.data(), static_cast<std::size_t>(received));
    }
    ::close(fd);

    const auto line_end = wire_response.find("\r\n");
    const auto header_end = wire_response.find("\r\n\r\n");
    if (line_end == std::string::npos || header_end == std::string::npos)
        return std::nullopt;
    const std::string_view status_line(wire_response.data(), line_end);
    const auto first_space = status_line.find(' ');
    if (first_space == std::string_view::npos)
        return std::nullopt;
    const auto second_space = status_line.find(' ', first_space + 1);
    const auto code_end = second_space == std::string_view::npos
        ? status_line.size() : second_space;
    int status = 0;
    const auto code = status_line.substr(first_space + 1, code_end - first_space - 1);
    const auto parsed = std::from_chars(code.data(), code.data() + code.size(), status);
    if (parsed.ec != std::errc{} || parsed.ptr != code.data() + code.size())
        return std::nullopt;

    LocalCapsResponse response;
    response.status = status;
    response.body = wire_response.substr(header_end + 4);
    return response;
}

bool VisualPresencePreflight()
{
    const auto response = PostLocalCaps("/api/presence/visual/preflight", "{}");
    if (!response || response->status != 200 || !ResponseOk(response->body) ||
        response->body.find("\"allowed\":true") == std::string::npos)
    {
        std::cerr << "Core host.camera capability is not authorized. No camera portal request was made.\n";
        return false;
    }
    return true;
}

bool EnableVisualPresence()
{
    const auto response = PostLocalCaps(
        "/api/presence/visual/enable",
        R"({"enabled":true,"portal_permission_confirmed":true})");
    if (!response || response->status != 200 || !ResponseOk(response->body))
    {
        std::cerr << "Core did not enable visual-presence greetings after portal permission.\n";
        return false;
    }
    return true;
}

bool DisableVisualPresence()
{
    const auto direct = SendMissionControlRequest("presence-owner-face-stop");
    if (direct && ResponseOk(*direct) &&
        direct->find("\"enabled\":false") != std::string::npos)
        return true;

    const auto response = PostLocalCaps(
        "/api/presence/visual/enable",
        R"({"enabled":false,"portal_permission_confirmed":false})", true);
    return response && response->status == 200 && ResponseOk(response->body);
}

bool SendVisualActivityEvent()
{
    const auto response = PostLocalCaps(
        "/api/presence/visual/activity", R"({"detected":true})");
    if (!response)
        return false;
    if (response->status == 202)
        return ResponseOk(response->body);
    if (response->status == 409)
    {
        // Quiet hours, cooldown, user activity, or an active conversation are
        // policy suppressions, not camera transport failures.
        return response->body.find("presence_greeting_suppressed_") != std::string::npos;
    }
    return false;
}

std::optional<std::string> VisualStatusPath()
{
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (runtime == nullptr || runtime[0] != '/')
        return std::nullopt;
    std::string path(runtime);
    path += "/sovereign-visual-activity.status";
    if (path.size() >= 4096)
        return std::nullopt;
    return path;
}

bool ValidVisualState(std::string_view state)
{
    static constexpr std::array<std::string_view, 10> states{
        "STARTING", "CAMERA_PERMISSION_REQUESTED", "OWNER_FACE_VERIFICATION_ACTIVE",
        "OWNER_VERIFIED", "PERMISSION_GRANTED", "ACTIVE", "STOPPING", "STOPPED",
        "OWNER_PRESENCE_EXPIRED", "ERROR"};
    return std::find(states.begin(), states.end(), state) != states.end();
}

std::optional<std::uint64_t> ProcessStartTicks(pid_t pid)
{
    if (pid <= 1)
        return std::nullopt;
    const std::string path = "/proc/" + std::to_string(pid) + "/stat";
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return std::nullopt;
    std::array<char, 4096> bytes{};
    const auto count = ::read(fd, bytes.data(), bytes.size());
    ::close(fd);
    if (count <= 0 || static_cast<std::size_t>(count) >= bytes.size())
        return std::nullopt;

    const std::string_view stat_line(bytes.data(), static_cast<std::size_t>(count));
    const auto command_end = stat_line.rfind(')');
    if (command_end == std::string_view::npos || command_end + 1 >= stat_line.size())
        return std::nullopt;

    // /proc/<pid>/stat field 2 is parenthesized and may contain spaces.
    // After its final ')', the first token is field 3; starttime is field 22.
    const std::string_view fields = stat_line.substr(command_end + 1);
    std::size_t cursor = 0;
    for (int field = 3; field <= 22; ++field)
    {
        while (cursor < fields.size() && fields[cursor] == ' ')
            ++cursor;
        if (cursor >= fields.size())
            return std::nullopt;
        const auto end = fields.find(' ', cursor);
        const auto token_end = end == std::string_view::npos ? fields.size() : end;
        if (field == 22)
        {
            std::uint64_t start_ticks = 0;
            const auto token = fields.substr(cursor, token_end - cursor);
            const auto parsed = std::from_chars(
                token.data(), token.data() + token.size(), start_ticks);
            if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size() ||
                start_ticks == 0)
                return std::nullopt;
            return start_ticks;
        }
        cursor = token_end;
    }
    return std::nullopt;
}

bool IsVisualActivityProcess(pid_t pid, std::uint64_t expected_start_ticks)
{
    if (pid <= 1 || pid == ::getpid() || expected_start_ticks == 0)
        return false;

    const std::string proc_root = "/proc/" + std::to_string(pid);
    struct stat process_status {};
    struct stat own_executable {};
    struct stat target_executable {};
    const std::string target_executable_path = proc_root + "/exe";
    if (::stat(proc_root.c_str(), &process_status) != 0 ||
        process_status.st_uid != ::getuid() ||
        ::stat("/proc/self/exe", &own_executable) != 0 ||
        ::stat(target_executable_path.c_str(), &target_executable) != 0 ||
        own_executable.st_dev != target_executable.st_dev ||
        own_executable.st_ino != target_executable.st_ino)
        return false;

    const auto actual_start_ticks = ProcessStartTicks(pid);
    if (!actual_start_ticks || *actual_start_ticks != expected_start_ticks)
        return false;

    const std::string command_line_path = proc_root + "/cmdline";
    const int fd = ::open(command_line_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    std::array<char, 4096> command_line{};
    const auto count = ::read(fd, command_line.data(), command_line.size());
    ::close(fd);
    if (count <= 0)
        return false;

    const std::string_view arguments(
        command_line.data(), static_cast<std::size_t>(count));
    const auto executable_end = arguments.find('\0');
    if (executable_end == std::string_view::npos)
        return false;
    const auto mode_end = arguments.find('\0', executable_end + 1);
    const auto mode = arguments.substr(
        executable_end + 1,
        (mode_end == std::string_view::npos ? arguments.size() : mode_end) -
            executable_end - 1);
    return mode == "--visual-activity" || mode == "--owner-face-presence";
}

struct VisualStatusRecord
{
    pid_t pid{-1};
    std::uint64_t start_ticks{0};
    std::string state;
    unsigned int prompt_code{0};
};

std::optional<VisualStatusRecord> ReadVisualStatusRecord()
{
    const auto path = VisualStatusPath();
    if (!path)
        return std::nullopt;
    const int fd = ::open(path->c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return std::nullopt;
    struct stat status {};
    if (::fstat(fd, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_uid != ::getuid() || status.st_nlink != 1 ||
        (status.st_mode & 0077) != 0 || status.st_size < 4 || status.st_size > 128)
    {
        ::close(fd);
        return std::nullopt;
    }
    std::array<char, 129> bytes{};
    const auto count = ::read(fd, bytes.data(), static_cast<std::size_t>(status.st_size));
    ::close(fd);
    if (count != status.st_size)
        return std::nullopt;
    std::string_view record(bytes.data(), static_cast<std::size_t>(count));
    while (!record.empty() && (record.back() == '\n' || record.back() == '\r'))
        record.remove_suffix(1);
    const auto first_separator = record.find(':');
    const auto second_separator = first_separator == std::string_view::npos
        ? std::string_view::npos : record.find(':', first_separator + 1);
    if (first_separator == std::string_view::npos ||
        second_separator == std::string_view::npos)
        return std::nullopt;
    long long raw_pid = 0;
    std::uint64_t raw_start_ticks = 0;
    const auto pid_text = record.substr(0, first_separator);
    const auto start_text = record.substr(
        first_separator + 1, second_separator - first_separator - 1);
    const auto parsed_pid = std::from_chars(
        pid_text.data(), pid_text.data() + pid_text.size(), raw_pid);
    const auto parsed_start = std::from_chars(
        start_text.data(), start_text.data() + start_text.size(), raw_start_ticks);
    const auto third_separator = record.find(':', second_separator + 1);
    const auto state = third_separator == std::string_view::npos
        ? record.substr(second_separator + 1)
        : record.substr(second_separator + 1, third_separator - second_separator - 1);
    unsigned int prompt_code = 0;
    if (third_separator != std::string_view::npos)
    {
        const auto prompt_text = record.substr(third_separator + 1);
        const auto parsed_prompt = std::from_chars(
            prompt_text.data(), prompt_text.data() + prompt_text.size(), prompt_code);
        if (parsed_prompt.ec != std::errc{} ||
            parsed_prompt.ptr != prompt_text.data() + prompt_text.size() ||
            prompt_code > 6)
            return std::nullopt;
    }
    if (parsed_pid.ec != std::errc{} || parsed_pid.ptr != pid_text.data() + pid_text.size() ||
        parsed_start.ec != std::errc{} || parsed_start.ptr != start_text.data() + start_text.size() ||
        raw_pid <= 1 || raw_pid > std::numeric_limits<pid_t>::max() ||
        raw_start_ticks == 0 || !ValidVisualState(state) ||
        (state != "OWNER_FACE_VERIFICATION_ACTIVE" && prompt_code != 0))
        return std::nullopt;
    return VisualStatusRecord{
        static_cast<pid_t>(raw_pid), raw_start_ticks, std::string(state), prompt_code};
}

bool WriteVisualStatus(std::string_view state, unsigned int prompt_code = 0)
{
    if (!ValidVisualState(state) || prompt_code > 6 ||
        (state != "OWNER_FACE_VERIFICATION_ACTIVE" && prompt_code != 0))
        return false;
    const auto path = VisualStatusPath();
    if (!path)
        return false;
    const int fd = ::open(path->c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return false;
    struct stat status {};
    if (::fstat(fd, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_uid != ::getuid() || status.st_nlink != 1 ||
        ::fchmod(fd, 0600) != 0 || ::ftruncate(fd, 0) != 0)
    {
        ::close(fd);
        return false;
    }
    const auto start_ticks = ProcessStartTicks(::getpid());
    if (!start_ticks)
    {
        ::close(fd);
        return false;
    }
    const std::string record = std::to_string(::getpid()) + ":" +
        std::to_string(*start_ticks) + ":" + std::string(state) + ":" +
        std::to_string(prompt_code) + "\n";
    std::size_t offset = 0;
    while (offset < record.size())
    {
        const auto written = ::write(fd, record.data() + offset, record.size() - offset);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
        {
            ::close(fd);
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    const bool synced = ::fsync(fd) == 0;
    ::close(fd);
    return synced;
}

bool ProcessAlive(pid_t pid)
{
    if (pid <= 1 || ::kill(pid, 0) == 0)
        return pid > 1;
    return errno == EPERM;
}

int HandleVisualControl(std::string_view action, std::string_view pid_text)
{
    pid_t requested_pid = -1;
    const auto parsed = std::from_chars(
        pid_text.data(), pid_text.data() + pid_text.size(), requested_pid);
    if (parsed.ec != std::errc{} || parsed.ptr != pid_text.data() + pid_text.size() ||
        requested_pid <= 1 || requested_pid == ::getpid())
        return 2;
    const auto record = ReadVisualStatusRecord();
    if (!record || record->pid != requested_pid ||
        !IsVisualActivityProcess(requested_pid, record->start_ticks))
        return 1;
    if (action == "check")
        return ProcessAlive(requested_pid) ? 0 : 1;
    if (action == "stop")
    {
#if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
        const int pidfd = static_cast<int>(::syscall(SYS_pidfd_open, requested_pid, 0));
        if (pidfd < 0)
            return 1;
        if (!IsVisualActivityProcess(requested_pid, record->start_ticks))
        {
            ::close(pidfd);
            return 1;
        }
        const long signalled = ::syscall(
            SYS_pidfd_send_signal, pidfd, SIGTERM, nullptr, 0);
        const int signal_error = errno;
        ::close(pidfd);
        errno = signal_error;
        return signalled == 0 ? 0 : 1;
#else
        return 1;
#endif
    }
    return 2;
}

bool RequireCameraCapability()
{
    const auto response = SendMissionControlRequest("camera-capability-check");
    if (!response || !ResponseOk(*response) ||
        response->find("\"allowed\":true") == std::string::npos)
    {
        std::cerr << "Core host.camera capability is not authorized. No camera portal request was made.\n";
        return false;
    }
    return true;
}

bool ValidCredentialId(std::string_view value)
{
    return !value.empty() && value.size() <= 64 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-';
        });
}

bool ValidSessionId(std::string_view value)
{
    return value.size() == 32 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return std::isxdigit(ch) != 0;
        });
}

bool JsonStringField(const std::string& json, std::string_view key, std::string& value)
{
    const std::string marker = "\"" + std::string(key) + "\":\"";
    const auto start = json.find(marker);
    if (start == std::string::npos)
        return false;
    const auto value_start = start + marker.size();
    const auto end = json.find('"', value_start);
    if (end == std::string::npos)
        return false;
    value.assign(json, value_start, end - value_start);
    return !value.empty();
}

bool ParseChallenge(const std::string& response, std::string& challenge_id,
    std::vector<unsigned int>& actions)
{
    if (!ResponseOk(response) || !JsonStringField(response, "challenge_id", challenge_id) ||
        !ValidSessionId(challenge_id))
        return false;
    const auto marker = response.find("\"actions\":[");
    if (marker == std::string::npos)
        return false;
    auto cursor = marker + std::string("\"actions\":[").size();
    actions.clear();
    while (cursor < response.size() && response[cursor] != ']')
    {
        while (cursor < response.size() &&
            (response[cursor] == ' ' || response[cursor] == ',' ||
             response[cursor] == '\t' || response[cursor] == '\r' ||
             response[cursor] == '\n'))
            ++cursor;
        if (cursor >= response.size() || response[cursor] == ']')
            break;
        if (response[cursor] < '0' || response[cursor] > '9')
            return false;
        unsigned int value = 0;
        while (cursor < response.size() && response[cursor] >= '0' &&
            response[cursor] <= '9')
        {
            value = value * 10U + static_cast<unsigned int>(response[cursor] - '0');
            ++cursor;
        }
        if (value < 1 || value > 4)
            return false;
        actions.push_back(value);
    }
    return actions.size() == 8 && cursor < response.size() && response[cursor] == ']';
}

void AppendU32(std::vector<std::uint8_t>& bytes, std::uint32_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value >> 24U));
    bytes.push_back(static_cast<std::uint8_t>(value >> 16U));
    bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
    bytes.push_back(static_cast<std::uint8_t>(value));
}

void AppendU64(std::vector<std::uint8_t>& bytes, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8)
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

std::uint64_t MonotonicMilliseconds()
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool OpenFramePipeline(int remote_fd, GstElement*& pipeline, GstElement*& sink_element)
{
    gst_init(nullptr, nullptr);
    const std::string description =
        "pipewiresrc fd=" + std::to_string(remote_fd) +
        " do-timestamp=true ! videoconvert ! videoscale ! videorate ! "
        "video/x-raw,format=BGR,width=320,height=240,framerate=2/1 ! "
        "appsink name=frames sync=false max-buffers=1 drop=true";
    GError* error = nullptr;
    pipeline = gst_parse_launch(description.c_str(), &error);
    if (pipeline == nullptr)
    {
        std::cerr << "Unable to construct PipeWire camera pipeline: "
                  << (error ? error->message : "unknown error") << "\n";
        if (error) g_error_free(error);
        return false;
    }
    if (error != nullptr)
    {
        std::cerr << "PipeWire camera pipeline could not be parsed: " << error->message << "\n";
        g_error_free(error);
        gst_object_unref(pipeline);
        pipeline = nullptr;
        return false;
    }
    sink_element = gst_bin_get_by_name(GST_BIN(pipeline), "frames");
    if (sink_element == nullptr)
    {
        std::cerr << "Camera pipeline did not create its frame sink.\n";
        gst_object_unref(pipeline);
        pipeline = nullptr;
        return false;
    }
    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    {
        std::cerr << "PipeWire camera pipeline could not start.\n";
        gst_object_unref(sink_element);
        gst_object_unref(pipeline);
        sink_element = nullptr;
        pipeline = nullptr;
        return false;
    }
    return true;
}

std::optional<std::vector<std::uint8_t>> CaptureFrame(GstElement* sink_element)
{
    GstSample* sample = gst_app_sink_try_pull_sample(
        GST_APP_SINK(sink_element), 5 * GST_SECOND);
    if (sample == nullptr)
    {
        std::cerr << "No camera frame arrived before the bounded capture timeout.\n";
        return std::nullopt;
    }

    std::optional<std::vector<std::uint8_t>> frame;
    GstCaps* caps = gst_sample_get_caps(sample);
    GstStructure* structure = caps ? gst_caps_get_structure(caps, 0) : nullptr;
    gint width = 0;
    gint height = 0;
    const char* format = structure ? gst_structure_get_string(structure, "format") : nullptr;
    GstBuffer* buffer = gst_sample_get_buffer(sample);
    GstMapInfo map{};
    if (structure != nullptr && format != nullptr &&
        std::string_view(format) == "BGR" &&
        gst_structure_get_int(structure, "width", &width) &&
        gst_structure_get_int(structure, "height", &height) &&
        width == static_cast<gint>(kFrameWidth) &&
        height == static_cast<gint>(kFrameHeight) &&
        buffer != nullptr && gst_buffer_map(buffer, &map, GST_MAP_READ))
    {
        if (map.size >= kFrameBytes)
            frame.emplace(map.data, map.data + kFrameBytes);
        gst_buffer_unmap(buffer, &map);
    }
    gst_sample_unref(sample);
    if (!frame)
        std::cerr << "Camera frame format or dimensions did not match the bounded BGR contract.\n";
    return frame;
}

bool WaitForCapture(
    const std::string& prompt,
    const std::function<bool(std::string_view)>& prompt_callback = {})
{
    if (prompt_callback && !prompt_callback(prompt))
        return false;
    std::cerr << prompt << " Hold position; capture in 2 seconds." << std::endl;
    for (int step = 0; step < 20; ++step)
    {
        if (g_stop_requested != 0)
        {
            std::cerr << "CAMERA_STOP_REQUESTED" << std::endl;
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return g_stop_requested == 0;
}

const char* ActionPrompt(unsigned int action)
{
    switch (action)
    {
    case 1: return "Turn your head to the left.";
    case 2: return "Turn your head to the right.";
    case 3: return "Tilt your head up.";
    case 4: return "Tilt your head down.";
    default: return "Unknown head-pose action.";
    }
}

unsigned int FacePromptCode(std::string_view prompt)
{
    if (prompt == "Look straight at the camera.") return 1;
    if (prompt == "Turn your head to the left.") return 2;
    if (prompt == "Turn your head to the right.") return 3;
    if (prompt == "Tilt your head up.") return 4;
    if (prompt == "Tilt your head down.") return 5;
    if (prompt == "Return your head to the center.") return 6;
    return 0;
}

bool CaptureProof(int remote_fd, const std::string& challenge_id,
    const std::vector<unsigned int>& actions, std::vector<std::uint8_t>& proof,
    const std::function<bool(std::string_view)>& prompt_callback = {})
{
    if (actions.size() != 8 || !ValidSessionId(challenge_id))
        return false;
    GstElement* pipeline = nullptr;
    GstElement* sink_element = nullptr;
    if (!OpenFramePipeline(remote_fd, pipeline, sink_element))
        return false;

    proof.clear();
    proof.reserve(32 + 17 * (24 + kFrameBytes));
    const std::array<std::uint8_t, 8> magic{'S', 'O', 'F', 'A', 'C', 'E', '0', '2'};
    proof.insert(proof.end(), magic.begin(), magic.end());
    AppendU32(proof, 2);
    AppendU32(proof, 17);
    const auto hex_nibble = [](char ch) -> std::uint8_t {
        if (ch >= '0' && ch <= '9') return static_cast<std::uint8_t>(ch - '0');
        if (ch >= 'a' && ch <= 'f') return static_cast<std::uint8_t>(ch - 'a' + 10);
        return static_cast<std::uint8_t>(ch - 'A' + 10);
    };
    for (std::size_t i = 0; i < challenge_id.size(); i += 2)
        proof.push_back(static_cast<std::uint8_t>(
            (hex_nibble(challenge_id[i]) << 4U) | hex_nibble(challenge_id[i + 1])));

    auto capture_and_append = [&]() {
        auto frame = CaptureFrame(sink_element);
        if (!frame)
            return false;
        SensitiveByteVectorWiper frame_wiper{*frame};
        AppendU64(proof, MonotonicMilliseconds());
        AppendU32(proof, kFrameWidth);
        AppendU32(proof, kFrameHeight);
        AppendU32(proof, kFrameChannels);
        AppendU32(proof, static_cast<std::uint32_t>(kFrameBytes));
        proof.insert(proof.end(), frame->begin(), frame->end());
        OPENSSL_cleanse(frame->data(), frame->size());
        return true;
    };

    const auto wait_for_prompt = [&](const std::string& prompt) {
        return WaitForCapture(prompt, prompt_callback);
    };
    bool captured = wait_for_prompt("Look straight at the camera.") && capture_and_append();
    for (const auto action : actions)
    {
        if (!captured)
            break;
        captured = wait_for_prompt(ActionPrompt(action)) && capture_and_append();
        if (!captured)
            break;
        captured = wait_for_prompt("Return your head to the center.") && capture_and_append();
    }

    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(sink_element);
    gst_object_unref(pipeline);
    if (!captured || proof.size() > kMaximumProofBytes)
    {
        if (!proof.empty())
            OPENSSL_cleanse(proof.data(), proof.size());
        proof.clear();
        return false;
    }
    return proof.size() == 32 + 17 * (24 + kFrameBytes);
}

std::string HexEncode(std::string_view bytes)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(bytes.size() * 2);
    for (const unsigned char byte : bytes)
    {
        hex.push_back(digits[byte >> 4U]);
        hex.push_back(digits[byte & 0x0FU]);
    }
    return hex;
}

std::string HexEncode(const std::vector<std::uint8_t>& bytes)
{
    return HexEncode(std::string_view(
        reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

std::string OwnerSessionFromEnvironment()
{
    const char* session = std::getenv("SOVEREIGN_OWNER_SESSION_ID");
    std::string value = session ? session : "";
    if (session != nullptr)
        static_cast<void>(::unsetenv("SOVEREIGN_OWNER_SESSION_ID"));
    return value;
}

bool RunOwnerFaceEnrollment(const std::string& credential_id)
{
    auto session_id = OwnerSessionFromEnvironment();
    SensitiveStringWiper session_wiper{session_id};
    if (!ValidCredentialId(credential_id) || !ValidSessionId(session_id))
    {
        std::cerr << "Enrollment requires a valid credential ID and SOVEREIGN_OWNER_SESSION_ID.\n";
        return false;
    }
    if (!RequireCameraCapability())
        return false;

    const auto preflight_response = SendMissionControlRequest(
        "owner-face-enrollment-preflight " + session_id + " " + credential_id);
    if (!preflight_response || !ResponseOk(*preflight_response))
    {
        std::cerr << "Core did not authorize face enrollment for the active Owner session.\n";
        return false;
    }

    CameraPortalSession camera;
    // The Core preflight authenticates the Owner and checks host.camera before
    // the OS asks for camera permission. The one-shot challenge starts only
    // after the Owner has granted portal access, preserving its full 45 seconds.
    if (!RequestCameraPermission(camera))
        return false;

    const auto challenge_response = SendMissionControlRequest(
        "owner-face-enrollment-challenge " + session_id + " " + credential_id);
    if (!challenge_response)
        return false;
    std::string challenge_id;
    std::vector<unsigned int> actions;
    if (!ParseChallenge(*challenge_response, challenge_id, actions))
    {
        std::cerr << "Core rejected the face enrollment challenge: "
                  << *challenge_response << "\n";
        return false;
    }

    if (!OpenCameraRemote(camera))
        return false;

    std::cerr << "Owner face enrollment challenge issued; follow the six pose prompts.\n";
    std::vector<std::uint8_t> proof;
    SensitiveByteVectorWiper proof_wiper{proof};
    if (!CaptureProof(camera.remote_fd, challenge_id, actions, proof))
    {
        std::cerr << "Face enrollment capture failed; no template was written.\n";
        return false;
    }
    std::string proof_hex = HexEncode(proof);
    SensitiveStringWiper proof_hex_wiper{proof_hex};
    OPENSSL_cleanse(proof.data(), proof.size());
    proof.clear();
    auto request = "owner-face-enrollment-proof " + session_id + " " +
        credential_id + " " + challenge_id + " " + proof_hex;
    OPENSSL_cleanse(proof_hex.data(), proof_hex.size());
    auto response = SendMissionControlRequest(std::move(request));
    if (!response || !ResponseOk(*response))
    {
        std::cerr << "Owner face enrollment failed: "
                  << (response ? *response : "IPC failure") << "\n";
        return false;
    }
    std::cout << *response << "\n";
    return true;
}

bool OwnerFaceVerificationPreflight(const std::string& credential_id)
{
    if (!ValidCredentialId(credential_id))
    {
        std::cerr << "Invalid face credential ID.\n";
        return false;
    }
    if (!RequireCameraCapability())
        return false;
    auto response = SendMissionControlRequest(
        "owner-face-verification-preflight " + credential_id);
    if (!response || !ResponseOk(*response) ||
        response->find("\"ready\":true") == std::string::npos)
    {
        std::cerr << "Core reports that the enrolled Owner face credential is not ready; no camera portal request was made.\n";
        return false;
    }
    return true;
}

std::optional<std::string> PerformOwnerFaceVerification(
    const std::string& credential_id,
    CameraPortalSession& camera,
    const std::function<bool(std::string_view)>& prompt_callback = {})
{
    auto challenge_response = SendMissionControlRequest(
        "owner-face-verification-challenge " + credential_id);
    if (!challenge_response)
        return std::nullopt;
    SensitiveStringWiper challenge_response_wiper{*challenge_response};

    std::string challenge_id;
    std::vector<unsigned int> actions;
    if (!ParseChallenge(*challenge_response, challenge_id, actions))
    {
        std::cerr << "Owner face verification is unavailable: "
                  << *challenge_response << "\n";
        return std::nullopt;
    }
    if (!OpenCameraRemote(camera))
        return std::nullopt;

    std::cerr << "Owner face verification challenge issued; follow the six pose prompts.\n";
    std::vector<std::uint8_t> proof;
    SensitiveByteVectorWiper proof_wiper{proof};
    if (!CaptureProof(camera.remote_fd, challenge_id, actions, proof, prompt_callback))
    {
        std::cerr << "Face verification capture failed.\n";
        return std::nullopt;
    }
    std::string proof_hex = HexEncode(proof);
    SensitiveStringWiper proof_hex_wiper{proof_hex};
    OPENSSL_cleanse(proof.data(), proof.size());
    proof.clear();
    auto request = "owner-face-verification-proof " + credential_id + " " +
        challenge_id + " " + proof_hex;
    OPENSSL_cleanse(proof_hex.data(), proof_hex.size());
    auto response = SendMissionControlRequest(std::move(request));
    if (!response || !ResponseOk(*response))
    {
        std::cerr << "Owner face verification failed: "
                  << (response ? *response : "IPC failure") << "\n";
        if (response)
        {
            SensitiveStringWiper failed_response_wiper{*response};
        }
        return std::nullopt;
    }
    SensitiveStringWiper response_wiper{*response};
    std::string verified_session_id;
    if (!JsonStringField(*response, "session_id", verified_session_id) ||
        !ValidSessionId(verified_session_id))
    {
        if (!verified_session_id.empty())
            OPENSSL_cleanse(verified_session_id.data(), verified_session_id.size());
        std::cerr << "Core returned an invalid Owner verification session identifier.\n";
        return std::nullopt;
    }
    return verified_session_id;
}

bool RunOwnerFaceVerification(const std::string& credential_id)
{
    // A verified Owner session is a bearer credential. Require a dedicated
    // inherited pipe before any camera work, and never echo it to a terminal.
    const auto session_output_fd = OwnerSessionOutputFd();
    if (!session_output_fd || !OwnerFaceVerificationPreflight(credential_id))
        return false;

    CameraPortalSession camera;
    if (!RequestCameraPermission(camera))
        return false;
    auto verified_session_id = PerformOwnerFaceVerification(credential_id, camera);
    if (!verified_session_id)
        return false;
    SensitiveStringWiper verified_session_wiper{*verified_session_id};
    if (!WriteOwnerSession(*session_output_fd, *verified_session_id))
    {
        std::cerr << "Owner face verification succeeded in Core but the private session handoff failed; the session will expire normally.\n";
        return false;
    }
    std::cerr << "OWNER_FACE_VERIFIED — authenticated Owner session handed to the private pipe.\n";
    return true;
}

bool RunOwnerFaceRevocation(const std::string& credential_id)
{
    auto session_id = OwnerSessionFromEnvironment();
    SensitiveStringWiper session_wiper{session_id};
    if (!ValidCredentialId(credential_id) || !ValidSessionId(session_id))
    {
        std::cerr << "Revocation requires a valid credential ID and SOVEREIGN_OWNER_SESSION_ID.\n";
        return false;
    }
    const auto response = SendMissionControlRequest(
        "owner-face-revoke " + session_id + " " + credential_id);
    if (!response || !ResponseOk(*response))
    {
        std::cerr << "Owner face revocation failed: "
                  << (response ? *response : "IPC failure") << "\n";
        return false;
    }
    std::cout << *response << "\n";
    return true;
}

bool CaptureOneFrame(int remote_fd)
{
    GstElement* pipeline = nullptr;
    GstElement* sink_element = nullptr;
    if (!OpenFramePipeline(remote_fd, pipeline, sink_element))
        return false;
    auto frame = CaptureFrame(sink_element);
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(sink_element);
    gst_object_unref(pipeline);
    if (!frame)
        return false;
    SensitiveByteVectorWiper frame_wiper{*frame};
    std::cout << "CAMERA_FRAME_CAPTURED width=" << kFrameWidth
              << " height=" << kFrameHeight
              << " bytes=" << frame->size()
              << " retained=false\n";
    OPENSSL_cleanse(frame->data(), frame->size());
    return true;
}

bool RunVisualActivity(std::optional<std::string> owner_credential_id = std::nullopt)
{
    const bool owner_required = owner_credential_id.has_value();
    if (const auto existing = ReadVisualStatusRecord();
        existing && existing->pid != ::getpid() && ProcessAlive(existing->pid))
    {
        std::cerr << "A visual-activity camera helper is already running for this user.\n";
        return false;
    }
    if (!WriteVisualStatus("STARTING"))
    {
        std::cerr << "A private XDG_RUNTIME_DIR status file is required. No camera portal request was made.\n";
        return false;
    }

    bool service_enabled = false;
    bool failed = false;
    bool owner_presence_expired = false;
    GstElement* pipeline = nullptr;
    GstElement* sink_element = nullptr;
    CameraPortalSession camera;

    if (g_stop_requested != 0)
    {
        failed = false;
    }
    else if (!VisualPresencePreflight())
    {
        failed = g_stop_requested == 0;
    }
    else if (owner_required && !OwnerFaceVerificationPreflight(*owner_credential_id))
    {
        failed = g_stop_requested == 0;
    }
    else if (g_stop_requested != 0)
    {
        failed = false;
    }
    else if (!WriteVisualStatus("CAMERA_PERMISSION_REQUESTED"))
    {
        failed = true;
    }
    else if (!RequestCameraPermission(camera))
    {
        failed = g_stop_requested == 0;
    }
    else if (g_stop_requested != 0)
    {
        failed = false;
    }
    else if (!WriteVisualStatus("PERMISSION_GRANTED"))
    {
        failed = true;
    }
    else if (owner_required)
    {
        if (!WriteVisualStatus("OWNER_FACE_VERIFICATION_ACTIVE"))
        {
            failed = true;
        }
        else
        {
            const auto prompt_callback = [](std::string_view prompt) {
                return WriteVisualStatus(
                    "OWNER_FACE_VERIFICATION_ACTIVE", FacePromptCode(prompt));
            };
            auto verified_session_id = PerformOwnerFaceVerification(
                *owner_credential_id, camera, prompt_callback);
            if (!verified_session_id)
            {
                failed = g_stop_requested == 0;
            }
            else
            {
                SensitiveStringWiper verified_session_wiper{*verified_session_id};
                // Enable is followed by a Core-validated session bind. Cleanup
                // disables even if either request is interrupted.
                service_enabled = true;
                if (!EnableVisualPresence())
                {
                    failed = g_stop_requested == 0;
                }
                else
                {
                    std::string bind_request =
                        "presence-owner-face-bind " + *verified_session_id;
                    SensitiveStringWiper bind_request_wiper{bind_request};
                    const auto bind_response =
                        SendMissionControlRequest(std::move(bind_request));
                    if (!bind_response || !ResponseOk(*bind_response) ||
                        bind_response->find("\"active\":true") == std::string::npos)
                    {
                        std::cerr << "Core rejected the Owner face-presence binding.\n";
                        failed = g_stop_requested == 0;
                    }
                    else if (!WriteVisualStatus("OWNER_VERIFIED") ||
                             !OpenFramePipeline(camera.remote_fd, pipeline, sink_element) ||
                             !WriteVisualStatus("ACTIVE"))
                    {
                        failed = g_stop_requested == 0;
                    }
                }
            }
        }
    }
    else
    {
        // An enable request may reach Core even if the response is interrupted
        // by stop. Mark it for unconditional disable during cleanup.
        service_enabled = true;
        if (!EnableVisualPresence())
        {
            failed = g_stop_requested == 0;
        }
        else if (!OpenCameraRemote(camera) ||
                 !OpenFramePipeline(camera.remote_fd, pipeline, sink_element) ||
                 !WriteVisualStatus("ACTIVE"))
        {
            failed = g_stop_requested == 0;
        }
    }

    if (!failed && service_enabled && pipeline != nullptr && sink_element != nullptr)
    {
        std::cerr << (owner_required
            ? "OWNER_FACE_SESSION_BOUND — motion-only sampling; the current person is not identified; no frames are sent or saved.\n"
            : "VISUAL_ACTIVITY_ACTIVE — motion-only sampling; no frames are sent to Core or saved.\n");
        sovereign::presence::VisualActivityDetector detector;
        bool previous_activity = false;
        auto next_owner_status_check = std::chrono::steady_clock::now();
        while (g_stop_requested == 0)
        {
            if (owner_required &&
                std::chrono::steady_clock::now() >= next_owner_status_check)
            {
                const auto owner_status = SendMissionControlRequest(
                    "presence-owner-face-status");
                if (!owner_status || !ResponseOk(*owner_status))
                {
                    if (g_stop_requested == 0)
                        failed = true;
                    break;
                }
                if (owner_status->find("\"active\":true") == std::string::npos)
                {
                    owner_presence_expired = true;
                    break;
                }
                next_owner_status_check = std::chrono::steady_clock::now() +
                    std::chrono::seconds(2);
            }

            auto frame = CaptureFrame(sink_element);
            if (!frame)
            {
                if (g_stop_requested == 0)
                    failed = true;
                break;
            }

            SensitiveByteVectorWiper frame_wiper{*frame};
            const sovereign::presence::VisualActivityFrameView view{
                kFrameWidth, kFrameHeight, kFrameChannels,
                std::span<const std::uint8_t>(frame->data(), frame->size()),
                MonotonicMilliseconds()};
            const auto observation = detector.Process(view);
            OPENSSL_cleanse(frame->data(), frame->size());
            frame->clear();
            if (!observation.valid)
            {
                std::cerr << "Visual activity frame validation failed; stopping capture.\n";
                failed = true;
                break;
            }

            if (observation.activity_detected && !previous_activity)
            {
                if (!SendVisualActivityEvent())
                {
                    if (g_stop_requested == 0)
                    {
                        std::cerr << "Visual activity API became unavailable or was disabled; stopping capture.\n";
                        failed = true;
                    }
                    break;
                }
            }
            previous_activity = observation.activity_detected;
        }
    }

    static_cast<void>(WriteVisualStatus("STOPPING"));
    if (pipeline != nullptr)
    {
        static_cast<void>(gst_element_set_state(pipeline, GST_STATE_NULL));
        gst_object_unref(sink_element);
        gst_object_unref(pipeline);
    }
    if (service_enabled && !DisableVisualPresence())
    {
        std::cerr << "Core visual-presence disable confirmation failed; camera capture is still being closed.\n";
        failed = true;
    }
    if (camera.remote_fd >= 0)
    {
        ::close(camera.remote_fd);
        camera.remote_fd = -1;
        if (camera.active_indicator)
            std::cerr << "CAMERA_STOPPED" << std::endl;
        camera.active_indicator = false;
    }
    if (camera.portal != nullptr)
    {
        g_object_unref(camera.portal);
        camera.portal = nullptr;
    }
    static_cast<void>(WriteVisualStatus(
        failed ? "ERROR" : (owner_presence_expired ? "OWNER_PRESENCE_EXPIRED" : "STOPPED")));
    return !failed;
}

void PrintUsage()
{
    std::cout
        << "Usage: sovereign-camera-portal --help\n"
        << "       sovereign-camera-portal --check-camera\n"
        << "       sovereign-camera-portal --capture-once\n"
        << "       sovereign-camera-portal --visual-activity\n"
        << "       sovereign-camera-portal --owner-face-presence <credential-id>\n"
        << "       sovereign-camera-portal --control <check|stop> <pid>\n"
        << "       sovereign-camera-portal --owner-face-enroll <credential-id>\n"
        << "       sovereign-camera-portal --owner-face-verify <credential-id>\n"
        << "       sovereign-camera-portal --owner-face-revoke <credential-id>\n\n"
        << "--check-camera queries camera availability without requesting access.\n"
        << "--capture-once requires Core host.camera and an explicit OS camera-portal grant.\n"
        << "--visual-activity is a user-started, continuous motion-only mode. It checks Core host.camera\n"
        << "before requesting portal permission, sends only boolean activity events to the local sidecar,\n"
        << "and closes capture/disable state on stop. Raw frames are never sent to Core or persisted.\n"
        << "--owner-face-presence requires an enrolled, threshold-qualified Owner face credential. Core\n"
        << "preflight runs before portal access; a randomized eight-action, 17-frame verification then binds a short-lived\n"
        << "Owner session to visual activity. Core status is checked every 2 seconds; expiry/revocation\n"
        << "stops capture. Motion remains non-identifying and never claims the current person is the Owner.\n"
        << "--control check|stop manages the private XDG_RUNTIME_DIR visual-activity process status.\n"
        << "Face enrollment/standalone verification uses terminal pose prompts. Presence verification\n"
        << "publishes pose prompts through its private runtime status file. Raw frames remain in memory only.\n"
        << "Face verification requires SOVEREIGN_OWNER_SESSION_FD to name an inherited write-only pipe;\n"
        << "the authenticated session token is never printed to the terminal or written to a file.\n";
}
} // namespace

int main(int argc, char** argv)
{
    std::signal(SIGINT, RequestStop);
    std::signal(SIGTERM, RequestStop);
    std::signal(SIGPIPE, SIG_IGN);
    if (argc == 2 && (std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h"))
    {
        PrintUsage();
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "--control")
        return HandleVisualControl(argv[2], argv[3]);
    if (argc == 2 && std::string(argv[1]) == "--visual-activity")
        return RunVisualActivity() ? 0 : 3;
    if (argc == 3 && std::string(argv[1]) == "--owner-face-presence")
        return RunVisualActivity(std::string(argv[2])) ? 0 : 3;
    if (argc == 2 && std::string(argv[1]) == "--check-camera")
    {
        GError* error = nullptr;
        XdpPortal* portal = xdp_portal_initable_new(&error);
        if (portal == nullptr)
        {
            std::cerr << "Desktop camera portal is unavailable: "
                      << (error ? error->message : "unknown error") << "\n";
            if (error) g_error_free(error);
            return 2;
        }
        const bool present = xdp_portal_is_camera_present(portal);
        std::cout << (present ? "CAMERA_AVAILABLE" : "CAMERA_NOT_AVAILABLE") << "\n";
        g_object_unref(portal);
        return present ? 0 : 1;
    }
    if (argc == 3 && std::string(argv[1]) == "--owner-face-enroll")
        return RunOwnerFaceEnrollment(argv[2]) ? 0 : 3;
    if (argc == 3 && std::string(argv[1]) == "--owner-face-verify")
        return RunOwnerFaceVerification(argv[2]) ? 0 : 3;
    if (argc == 3 && std::string(argv[1]) == "--owner-face-revoke")
        return RunOwnerFaceRevocation(argv[2]) ? 0 : 3;
    if (argc == 2 && std::string(argv[1]) == "--capture-once")
    {
        if (!RequireCameraCapability())
            return 3;
        CameraPortalSession camera;
        if (!OpenCameraPortal(camera))
            return 4;
        return CaptureOneFrame(camera.remote_fd) ? 0 : 5;
    }

    PrintUsage();
    return 2;
}
