#include <openssl/crypto.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{
constexpr std::size_t kMaximumRequestBytes = 8192;
constexpr std::size_t kMaximumResponseBytes = 4096;

struct SensitiveStringWiper
{
    std::string& value;
    ~SensitiveStringWiper()
    {
        if (!value.empty())
            OPENSSL_cleanse(value.data(), value.size());
    }
};

bool IsHex(std::string_view value, std::size_t expected_bytes)
{
    return value.size() == expected_bytes * 2 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return (ch >= '0' && ch <= '9') ||
                (ch >= 'a' && ch <= 'f') ||
                (ch >= 'A' && ch <= 'F');
        });
}

bool ValidCredentialId(std::string_view value)
{
    return !value.empty() && value.size() <= 64 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return (ch >= 'a' && ch <= 'z') ||
                (ch >= 'A' && ch <= 'Z') ||
                (ch >= '0' && ch <= '9') ||
                ch == '.' || ch == '_' || ch == '-';
        });
}

bool ParseFdEnvironment(const char* name, int required_access, int& fd)
{
    const char* environment_value = std::getenv(name);
    if (environment_value == nullptr || environment_value[0] == '\0')
        return false;
    const std::string text(environment_value);
    static_cast<void>(::unsetenv(name));

    int parsed = -1;
    const auto length = text.size();
    const auto result = std::from_chars(text.data(), text.data() + length, parsed);
    if (result.ec != std::errc{} || result.ptr != text.data() + length || parsed < 3)
        return false;

    const int flags = ::fcntl(parsed, F_GETFL);
    if (flags < 0 || (flags & O_ACCMODE) != required_access)
        return false;
    struct stat status {};
    if (::fstat(parsed, &status) != 0 || !S_ISFIFO(status.st_mode) ||
        status.st_uid != ::geteuid() || (status.st_mode & 0077) != 0 ||
        (status.st_mode & 0600) != 0600 || ::isatty(parsed))
        return false;
    fd = parsed;
    return true;
}

bool ReadOwnerSession(std::string& session)
{
    int fd = -1;
    if (!ParseFdEnvironment("SOVEREIGN_OWNER_SESSION_INPUT_FD", O_RDONLY, fd))
    {
        std::cerr << "An Owner session input FIFO is required; session IDs are not accepted in argv or environment text.\n";
        return false;
    }

    std::array<char, 64> buffer{};
    std::size_t used = 0;
    bool reached_eof = false;
    while (used < buffer.size())
    {
        const auto count = ::read(fd, buffer.data() + used, buffer.size() - used);
        if (count < 0 && errno == EINTR)
            continue;
        if (count == 0)
        {
            reached_eof = true;
            break;
        }
        if (count < 0)
            break;
        used += static_cast<std::size_t>(count);
    }
    ::close(fd);

    // Require one complete line and EOF, not merely a valid prefix. This
    // rejects appended or delayed extra bytes from the FIFO producer.
    const bool valid = reached_eof && used == 33 && buffer[32] == '\n' &&
        std::all_of(buffer.begin(), buffer.begin() + 32, [](unsigned char ch) {
            return (ch >= '0' && ch <= '9') ||
                (ch >= 'a' && ch <= 'f') ||
                (ch >= 'A' && ch <= 'F');
        });
    if (valid)
        session.assign(buffer.data(), 32);
    OPENSSL_cleanse(buffer.data(), buffer.size());
    return valid;
}

bool WriteOwnerSession(std::string_view session)
{
    if (!IsHex(session, 16))
        return false;
    int fd = -1;
    if (!ParseFdEnvironment("SOVEREIGN_OWNER_SESSION_OUTPUT_FD", O_WRONLY, fd))
    {
        std::cerr << "A write-only Owner session output FIFO is required; the verified session will not be printed.\n";
        return false;
    }

    std::string payload(session);
    payload.push_back('\n');
    std::size_t offset = 0;
    bool ok = true;
    while (offset < payload.size())
    {
        const auto count = ::write(fd, payload.data() + offset, payload.size() - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
        {
            ok = false;
            break;
        }
        offset += static_cast<std::size_t>(count);
    }
    OPENSSL_cleanse(payload.data(), payload.size());
    ::close(fd);
    return ok;
}

bool SendAll(int fd, std::string_view value)
{
    std::size_t offset = 0;
    while (offset < value.size())
    {
        const auto count = ::send(fd, value.data() + offset, value.size() - offset, MSG_NOSIGNAL);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return false;
        offset += static_cast<std::size_t>(count);
    }
    return true;
}

std::optional<std::string> SendCoreRequest(std::string request)
{
    if (request.empty() || request.size() > kMaximumRequestBytes)
    {
        std::cerr << "Trusted-device request exceeds the bounded IPC frame.\n";
        return std::nullopt;
    }
    const char* configured = std::getenv("SOVEREIGN_OWNER_TRUSTED_DEVICE_SOCKET");
    const std::string socket_path = configured && configured[0]
        ? configured : "/run/sovereign-owner-trusted-device/owner.sock";
    if (socket_path.size() >= sizeof(sockaddr_un{}.sun_path))
    {
        std::cerr << "Trusted-device IPC socket path is too long.\n";
        return std::nullopt;
    }

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
    {
        std::cerr << "Unable to create trusted-device IPC socket.\n";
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
        std::cerr << "Trusted-device IPC is unavailable or access was denied: "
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
        std::cerr << "Trusted-device IPC request could not be sent.\n";
        ::close(fd);
        return std::nullopt;
    }
    static_cast<void>(::shutdown(fd, SHUT_WR));

    std::string response;
    std::array<char, 512> buffer{};
    bool complete = false;
    while (response.size() < kMaximumResponseBytes)
    {
        const auto count = ::recv(fd, buffer.data(), buffer.size(), 0);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        const std::string_view chunk(buffer.data(), static_cast<std::size_t>(count));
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
    if (!complete || response.empty() || response.size() >= kMaximumResponseBytes)
    {
        std::cerr << "Trusted-device IPC returned an incomplete response.\n";
        if (!response.empty())
            OPENSSL_cleanse(response.data(), response.size());
        return std::nullopt;
    }
    return response;
}

bool ResponseOk(const std::string& response)
{
    return response.find(R"("ok":true)") != std::string::npos;
}

std::optional<std::string> JsonString(const std::string& json, std::string_view field)
{
    const std::string marker = std::string("\"") + std::string(field) + "\":\"";
    const auto start = json.find(marker);
    if (start == std::string::npos)
        return std::nullopt;
    const auto value_start = start + marker.size();
    const auto end = json.find('"', value_start);
    if (end == std::string::npos)
        return std::nullopt;
    return json.substr(value_start, end - value_start);
}

void PrintUsage()
{
    std::cout
        << "Usage:\n"
        << "  sovereign-owner-trusted-device enrollment-challenge <credential-id> <public-key-hex>\n"
        << "  sovereign-owner-trusted-device enrollment-proof <credential-id> <challenge-id> <signature-hex>\n"
        << "  sovereign-owner-trusted-device verification-challenge <credential-id>\n"
        << "  sovereign-owner-trusted-device verification-proof <credential-id> <challenge-id> <signature-hex>\n"
        << "  sovereign-owner-trusted-device revoke <credential-id>\n\n"
        << "The companion device keeps its Ed25519 private key. Challenge responses contain public signing payloads only.\n"
        << "Owner-gated commands read SOVEREIGN_OWNER_SESSION_INPUT_FD from an inherited read-only FIFO.\n"
        << "Verification writes the issued session only to SOVEREIGN_OWNER_SESSION_OUTPUT_FD, a write-only FIFO.\n";
}

int FailResponse(std::string& response)
{
    if (!response.empty())
        OPENSSL_cleanse(response.data(), response.size());
    std::cerr << "Trusted-device Core request was rejected.\n";
    return 4;
}
}

int main(int argc, char** argv)
{
    // A missing FIFO reader must be reported as an ordinary IPC failure.
    std::signal(SIGPIPE, SIG_IGN);
    if (argc == 2 && (std::string_view(argv[1]) == "--help" ||
        std::string_view(argv[1]) == "-h"))
    {
        PrintUsage();
        return 0;
    }
    if (argc < 2)
    {
        PrintUsage();
        return 2;
    }

    const std::string operation(argv[1]);
    std::string request;
    std::string owner_session;
    SensitiveStringWiper owner_session_wiper{owner_session};

    if (operation == "enrollment-challenge" && argc == 4)
    {
        if (!ValidCredentialId(argv[2]) || !IsHex(argv[3], 32))
        {
            std::cerr << "Invalid trusted-device credential ID or Ed25519 public key.\n";
            return 2;
        }
        if (!ReadOwnerSession(owner_session))
            return 2;
        request = "owner-trusted-device-enrollment-challenge " +
            owner_session + " " + argv[2] + " " + argv[3];
    }
    else if (operation == "enrollment-proof" && argc == 5)
    {
        if (!ValidCredentialId(argv[2]) || !IsHex(argv[3], 16) || !IsHex(argv[4], 64))
        {
            std::cerr << "Invalid trusted-device enrollment proof parameters.\n";
            return 2;
        }
        if (!ReadOwnerSession(owner_session))
            return 2;
        request = "owner-trusted-device-enrollment-proof " +
            owner_session + " " + argv[2] + " " + argv[3] + " " + argv[4];
    }
    else if (operation == "verification-challenge" && argc == 3)
    {
        if (!ValidCredentialId(argv[2]))
        {
            std::cerr << "Invalid trusted-device credential ID.\n";
            return 2;
        }
        request = "owner-trusted-device-verification-challenge " + std::string(argv[2]);
    }
    else if (operation == "verification-proof" && argc == 5)
    {
        if (!ValidCredentialId(argv[2]) || !IsHex(argv[3], 16) || !IsHex(argv[4], 64))
        {
            std::cerr << "Invalid trusted-device verification proof parameters.\n";
            return 2;
        }
        request = "owner-trusted-device-verification-proof " +
            std::string(argv[2]) + " " + argv[3] + " " + argv[4];
    }
    else if (operation == "revoke" && argc == 3)
    {
        if (!ValidCredentialId(argv[2]))
        {
            std::cerr << "Invalid trusted-device credential ID.\n";
            return 2;
        }
        if (!ReadOwnerSession(owner_session))
            return 2;
        request = "owner-trusted-device-revoke " + owner_session + " " + argv[2];
    }
    else
    {
        PrintUsage();
        return 2;
    }

    auto response = SendCoreRequest(std::move(request));
    if (!response)
        return 3;
    SensitiveStringWiper response_wiper{*response};
    if (!ResponseOk(*response))
        return FailResponse(*response);

    if (operation == "verification-proof")
    {
        auto session_id = JsonString(*response, "session_id");
        if (!session_id || !IsHex(*session_id, 16))
            return FailResponse(*response);
        SensitiveStringWiper session_wiper{*session_id};
        if (!WriteOwnerSession(*session_id))
            return FailResponse(*response);
        std::cout << "Trusted-device verification succeeded; Owner session delivered through protected FIFO.\n";
    }
    else
    {
        std::cout << *response << "\n";
    }
    return 0;
}
