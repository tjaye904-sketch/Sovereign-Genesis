#include "runtime_provider_control_socket.hpp"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <string>

#include <grp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

int main()
{
    using sovereign::daemon::RuntimeProviderControlSocket;
    const auto root = std::filesystem::temp_directory_path() /
        ("sovereign-runtime-control-socket-" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);
    std::filesystem::permissions(root, std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace);
    const auto path = root / "runtime.sock";

    // An owned but inactive socket is stale and may be reclaimed.
    const int stale = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(stale >= 0);
    sockaddr_un stale_address{};
    stale_address.sun_family = AF_UNIX;
    const auto stale_path = path.string();
    std::copy(stale_path.begin(), stale_path.end(), stale_address.sun_path);
    stale_address.sun_path[stale_path.size()] = '\0';
    assert(::bind(stale, reinterpret_cast<sockaddr*>(&stale_address), sizeof(stale_address)) == 0);
    ::close(stale);

    RuntimeProviderControlSocket server;
    std::string error;
    bool invoked = false;
    bool large_request_invoked = false;
    const auto* socket_group = ::getgrgid(::getegid());
    assert(socket_group != nullptr);
    assert(server.Open(path, [&](const std::string& request, uid_t uid, gid_t gid) {
        assert(uid == ::geteuid());
        assert(gid == ::getegid());
        if (request == "activate 0123456789abcdef0123456789abcdef fedcba9876543210fedcba9876543210")
            invoked = true;
        else if (request.rfind("owner-face-test ", 0) == 0 &&
            request.size() > 4096 && request.size() <= 8192)
            large_request_invoked = true;
        else
            assert(false);
        return std::string("{\"ok\":true}");
    }, error, 0660, socket_group->gr_name, ::geteuid(), 8192));
    struct stat socket_status {};
    assert(::lstat(path.c_str(), &socket_status) == 0);
    assert((socket_status.st_mode & 0777) == 0660);
    assert(socket_status.st_gid == ::getegid());

    RuntimeProviderControlSocket second_server;
    std::string second_error;
    assert(!second_server.Open(path, [](const std::string&, uid_t, gid_t) {
        return std::string("{\"ok\":true}");
    }, second_error));
    assert(second_error == "runtime_control_socket_already_active");
    // Drain the harmless connect probe made by the second-instance check.
    server.PollOnce();

    const int client = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(client >= 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const auto path_string = path.string();
    assert(path_string.size() < sizeof(address.sun_path));
    std::copy(path_string.begin(), path_string.end(), address.sun_path);
    address.sun_path[path_string.size()] = '\0';
    assert(::connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    const std::string request =
        "activate 0123456789abcdef0123456789abcdef fedcba9876543210fedcba9876543210\n";
    assert(::send(client, request.data(), request.size(), 0) ==
        static_cast<ssize_t>(request.size()));
    server.PollOnce();
    char response[128]{};
    const auto count = ::recv(client, response, sizeof(response), 0);
    assert(count > 0);
    assert(std::string(response, static_cast<std::size_t>(count)) == "{\"ok\":true}\n");
    assert(invoked);
    ::close(client);

    const int large_client = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(large_client >= 0);
    assert(::connect(large_client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    const std::string large_request = "owner-face-test " + std::string(5000, 'x') + "\n";
    assert(::send(large_client, large_request.data(), large_request.size(), 0) ==
        static_cast<ssize_t>(large_request.size()));
    server.PollOnce();
    const auto large_count = ::recv(large_client, response, sizeof(response), 0);
    assert(large_count > 0);
    assert(std::string(response, static_cast<std::size_t>(large_count)) == "{\"ok\":true}\n");
    assert(large_request_invoked);
    ::close(large_client);

    const int oversized_client = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(oversized_client >= 0);
    assert(::connect(oversized_client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    const std::string oversized_request = "owner-face-test " + std::string(9000, 'x') + "\n";
    assert(::send(oversized_client, oversized_request.data(), oversized_request.size(), 0) ==
        static_cast<ssize_t>(oversized_request.size()));
    server.PollOnce();
    const auto oversized_count = ::recv(oversized_client, response, sizeof(response), 0);
    assert(oversized_count > 0);
    assert(std::string(response, static_cast<std::size_t>(oversized_count)) ==
        "{\"ok\":false,\"error\":\"invalid_request_frame\"}\n");
    ::close(oversized_client);

    server.Close();
    assert(!std::filesystem::exists(path));
    std::filesystem::remove_all(root, ec);
    return 0;
}
