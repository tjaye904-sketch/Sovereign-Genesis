#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <sys/types.h>

namespace sovereign::daemon
{

// Single-threaded, nonblocking accept loop. The daemon calls PollOnce from its
// main loop so Core/Identity/Governance state is never concurrently mutated.
class RuntimeProviderControlSocket
{
public:
    using Handler = std::function<std::string(const std::string&, uid_t, gid_t)>;

    RuntimeProviderControlSocket() = default;
    ~RuntimeProviderControlSocket();
    RuntimeProviderControlSocket(const RuntimeProviderControlSocket&) = delete;
    RuntimeProviderControlSocket& operator=(const RuntimeProviderControlSocket&) = delete;

    [[nodiscard]] bool Open(const std::filesystem::path& path, Handler handler,
        std::string& error, mode_t socket_mode = 0600,
        const std::string& socket_group = {},
        uid_t allowed_uid = static_cast<uid_t>(-1),
        std::size_t max_request_bytes = 4096);
    void PollOnce() noexcept;
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return fd_ >= 0; }

private:
    int fd_{-1};
    std::filesystem::path path_;
    dev_t device_{0};
    ino_t inode_{0};
    Handler handler_;
    uid_t allowed_uid_{static_cast<uid_t>(-1)};
    std::size_t max_request_bytes_{4096};
};

} // namespace sovereign::daemon
