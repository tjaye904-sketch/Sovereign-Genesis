#include "runtime_provider_control_socket.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <grp.h>
#include <poll.h>
#include <string_view>

#include <openssl/crypto.h>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace sovereign::daemon
{
namespace
{
void SendAll(int fd, std::string_view value) noexcept
{
    std::size_t offset = 0;
    while (offset < value.size())
    {
        const auto count = ::send(fd, value.data() + offset, value.size() - offset, MSG_NOSIGNAL);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return;
        offset += static_cast<std::size_t>(count);
    }
}

bool SafeSocketParent(const std::filesystem::path& path)
{
    if (!path.is_absolute() || path.string().size() >= sizeof(sockaddr_un{}.sun_path))
        return false;
    const auto parent = path.parent_path();
    struct stat status {};
    if (::lstat(parent.c_str(), &status) != 0 || !S_ISDIR(status.st_mode) ||
        S_ISLNK(status.st_mode) || status.st_uid != ::geteuid() ||
        (status.st_mode & (S_IWGRP | S_IWOTH)) != 0)
        return false;
    return true;
}

std::string ErrorResponse(std::string_view code)
{
    return std::string("{\"ok\":false,\"error\":\"") + std::string(code) + "\"}\n";
}
} // namespace

RuntimeProviderControlSocket::~RuntimeProviderControlSocket()
{
    Close();
}

bool RuntimeProviderControlSocket::Open(const std::filesystem::path& path,
    Handler handler, std::string& error, mode_t socket_mode,
    const std::string& socket_group, uid_t allowed_uid,
    std::size_t max_request_bytes)
{
    error.clear();
    if (fd_ >= 0 || !handler || !SafeSocketParent(path) ||
        (socket_mode & 0007) != 0 || (socket_mode & ~0770) != 0 ||
        max_request_bytes == 0 || max_request_bytes > 16 * 1024 * 1024)
    {
        error = "runtime_control_socket_path_or_state_invalid";
        return false;
    }

    struct stat existing {};
    if (::lstat(path.c_str(), &existing) == 0)
    {
        if (!S_ISSOCK(existing.st_mode) || existing.st_uid != ::geteuid())
        {
            error = "runtime_control_socket_existing_path_not_owned_socket";
            return false;
        }

        // Never unlink a live listener. A second daemon must not silently
        // detach clients from the first daemon's still-open socket inode.
        const int probe = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (probe < 0)
        {
            error = "runtime_control_socket_stale_probe_failed";
            return false;
        }
        sockaddr_un probe_address{};
        probe_address.sun_family = AF_UNIX;
        const auto probe_path = path.string();
        std::memcpy(probe_address.sun_path, probe_path.c_str(), probe_path.size() + 1);
        const int probe_result = ::connect(probe,
            reinterpret_cast<sockaddr*>(&probe_address), sizeof(probe_address));
        const int probe_error = errno;
        ::close(probe);
        if (probe_result == 0 || probe_error == EINPROGRESS ||
            probe_error == EAGAIN || probe_error == EALREADY)
        {
            error = "runtime_control_socket_already_active";
            return false;
        }
        if (probe_error != ECONNREFUSED && probe_error != ENOENT)
        {
            error = "runtime_control_socket_stale_probe_inconclusive";
            return false;
        }
        struct stat rechecked {};
        if (::lstat(path.c_str(), &rechecked) != 0 || !S_ISSOCK(rechecked.st_mode) ||
            rechecked.st_uid != ::geteuid() || rechecked.st_dev != existing.st_dev ||
            rechecked.st_ino != existing.st_ino || ::unlink(path.c_str()) != 0)
        {
            error = "runtime_control_socket_stale_unlink_failed";
            return false;
        }
    }
    else if (errno != ENOENT)
    {
        error = "runtime_control_socket_path_inspection_failed";
        return false;
    }

    gid_t target_gid = ::getegid();
    if (!socket_group.empty())
    {
        const auto* group = ::getgrnam(socket_group.c_str());
        if (group == nullptr)
        {
            error = "runtime_control_socket_group_unavailable";
            return false;
        }
        target_gid = group->gr_gid;
    }

    const int socket_fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (socket_fd < 0)
    {
        error = "runtime_control_socket_create_failed";
        return false;
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const auto path_string = path.string();
    std::memcpy(address.sun_path, path_string.c_str(), path_string.size() + 1);
    const mode_t old_mask = ::umask(0077);
    const int bind_result = ::bind(socket_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    ::umask(old_mask);
    if (bind_result != 0)
    {
        error = "runtime_control_socket_bind_failed";
        ::close(socket_fd);
        return false;
    }
    const bool group_assigned = socket_group.empty() ||
        ::chown(path.c_str(), static_cast<uid_t>(-1), target_gid) == 0;
    if (!group_assigned || ::chmod(path.c_str(), socket_mode) != 0 ||
        ::listen(socket_fd, 8) != 0)
    {
        error = "runtime_control_socket_listen_or_permissions_failed";
        struct stat failed_bind {};
        if (::lstat(path.c_str(), &failed_bind) == 0 && S_ISSOCK(failed_bind.st_mode) &&
            failed_bind.st_uid == ::geteuid())
            static_cast<void>(::unlink(path.c_str()));
        ::close(socket_fd);
        return false;
    }
    struct stat bound {};
    if (::lstat(path.c_str(), &bound) != 0 || !S_ISSOCK(bound.st_mode) ||
        bound.st_uid != ::geteuid() || bound.st_gid != target_gid ||
        (bound.st_mode & 0777) != socket_mode)
    {
        error = "runtime_control_socket_post_bind_validation_failed";
        ::close(socket_fd);
        ::unlink(path.c_str());
        return false;
    }
    fd_ = socket_fd;
    path_ = path;
    device_ = bound.st_dev;
    inode_ = bound.st_ino;
    handler_ = std::move(handler);
    allowed_uid_ = allowed_uid;
    max_request_bytes_ = max_request_bytes;
    return true;
}

void RuntimeProviderControlSocket::PollOnce() noexcept
{
    if (fd_ < 0)
        return;
    const int client = ::accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
    if (client < 0)
        return;
    timeval timeout{15, 0};
    static_cast<void>(::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
    static_cast<void>(::setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)));

    std::string response;
    uid_t peer_uid = static_cast<uid_t>(-1);
    gid_t peer_gid = static_cast<gid_t>(-1);
    bool peer_allowed = false;
#if defined(SO_PEERCRED)
    ucred credentials{};
    socklen_t credentials_size = sizeof(credentials);
    if (::getsockopt(client, SOL_SOCKET, SO_PEERCRED, &credentials, &credentials_size) == 0 &&
        credentials_size == sizeof(credentials))
    {
        peer_uid = credentials.uid;
        peer_gid = credentials.gid;
        peer_allowed = (peer_uid == ::geteuid() && peer_gid == ::getegid()) ||
            peer_uid == allowed_uid_;
    }
    if (!peer_allowed)
        response = ErrorResponse("peer_credentials_rejected");
#else
    response = ErrorResponse("peer_credentials_unsupported");
#endif
    std::string request;
    if (peer_allowed)
    {
        std::array<char, 1024> buffer{};
        bool complete = false;
        bool invalid = false;
        while (request.size() <= max_request_bytes_)
        {
            const auto count = ::recv(client, buffer.data(), buffer.size(), 0);
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
            {
                invalid = true;
                break;
            }
            const std::string_view chunk(buffer.data(), static_cast<std::size_t>(count));
            const auto newline = chunk.find('\n');
            if (newline != std::string_view::npos)
            {
                if (newline + 1 != chunk.size())
                    invalid = true;
                request.append(chunk.substr(0, newline));
                complete = true;
                break;
            }
            request.append(chunk);
        }
        if (invalid || !complete || request.empty() || request.size() > max_request_bytes_)
            response = ErrorResponse("invalid_request_frame");
        else
        {
            try
            {
                response = handler_(request, peer_uid, peer_gid);
                if (response.empty() || response.size() > 4096 ||
                    response.find('\n') != std::string::npos)
                    response = ErrorResponse("invalid_handler_response");
                else
                    response.push_back('\n');
            }
            catch (...)
            {
                response = ErrorResponse("runtime_activation_handler_failed");
            }
        }
    }
    SendAll(client, response);
    if (request.rfind("owner-face-", 0) == 0 ||
        request.rfind("owner-trusted-device-", 0) == 0 ||
        request.rfind("presence-owner-face-", 0) == 0)
        OPENSSL_cleanse(request.data(), request.size());
    if (response.find("session_id") != std::string::npos)
        OPENSSL_cleanse(response.data(), response.size());
    ::close(client);
}

void RuntimeProviderControlSocket::Close() noexcept
{
    if (fd_ >= 0)
    {
        ::close(fd_);
        fd_ = -1;
    }
    if (!path_.empty())
    {
        struct stat current {};
        if (::lstat(path_.c_str(), &current) == 0 && S_ISSOCK(current.st_mode) &&
            current.st_dev == device_ && current.st_ino == inode_ &&
            current.st_uid == ::geteuid())
            static_cast<void>(::unlink(path_.c_str()));
    }
    path_.clear();
    handler_ = {};
    allowed_uid_ = static_cast<uid_t>(-1);
    max_request_bytes_ = 4096;
    device_ = 0;
    inode_ = 0;
}

} // namespace sovereign::daemon
