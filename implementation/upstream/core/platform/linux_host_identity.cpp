#include "host_identity.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>
#include <string>
#include <unordered_map>
#include <utility>

namespace sovereign::platform
{
namespace
{
constexpr std::size_t kMaximumOsReleaseBytes = 64U * 1024U;
constexpr std::size_t kMaximumOsReleaseLineBytes = 4096U;

std::string Trim(std::string value)
{
    const auto first = std::find_if_not(
        value.begin(), value.end(),
        [](unsigned char ch) { return ch == ' ' || ch == '\t' || ch == '\r'; });
    const auto last = std::find_if_not(
        value.rbegin(), value.rend(),
        [](unsigned char ch) { return ch == ' ' || ch == '\t' || ch == '\r'; }).base();
    if (first >= last)
    {
        return {};
    }
    return std::string(first, last);
}

bool DecodeValue(const std::string& raw, std::string& value)
{
    const auto trimmed = Trim(raw);
    if (trimmed.empty())
    {
        value.clear();
        return true;
    }

    if (trimmed.front() == '"')
    {
        std::istringstream stream(trimmed);
        stream >> std::quoted(value);
        if (!stream)
        {
            return false;
        }
        stream >> std::ws;
        return stream.eof();
    }

    if (trimmed.front() == '\'')
    {
        if (trimmed.size() < 2 || trimmed.back() != '\'')
        {
            return false;
        }
        value = trimmed.substr(1, trimmed.size() - 2);
        return value.find('\'') == std::string::npos;
    }

    if (trimmed.find_first_of(" \t\"'") != std::string::npos)
    {
        return false;
    }

    value = trimmed;
    return true;
}

bool IsKnownKey(const std::string& key)
{
    return key == "ID" ||
        key == "NAME" ||
        key == "VERSION_ID" ||
        key == "PRETTY_NAME" ||
        key == "ID_LIKE";
}

class LinuxHostIdentityProvider final : public HostIdentityProvider
{
public:
    [[nodiscard]] std::expected<
        HostIdentitySnapshot,
        HostIdentityError> Snapshot() const noexcept override
    {
        try
        {
            std::ifstream input("/etc/os-release");
            if (!input)
            {
                return std::unexpected(HostIdentityError::Unavailable);
            }

            std::unordered_map<std::string, std::string> values;
            std::string line;
            std::size_t total_bytes = 0;
            while (std::getline(input, line))
            {
                total_bytes += line.size() + 1U;
                if (line.size() > kMaximumOsReleaseLineBytes ||
                    total_bytes > kMaximumOsReleaseBytes)
                {
                    return std::unexpected(HostIdentityError::Malformed);
                }

                const auto trimmed = Trim(line);
                if (trimmed.empty() || trimmed.front() == '#')
                {
                    continue;
                }

                const auto separator = trimmed.find('=');
                if (separator == std::string::npos)
                {
                    continue;
                }

                const auto key = Trim(trimmed.substr(0, separator));
                if (!IsKnownKey(key))
                {
                    continue;
                }

                std::string value;
                if (!DecodeValue(trimmed.substr(separator + 1), value))
                {
                    return std::unexpected(HostIdentityError::Malformed);
                }
                values[key] = std::move(value);
            }

            if (input.bad())
            {
                return std::unexpected(HostIdentityError::Unavailable);
            }

            const auto id = values.find("ID");
            if (id == values.end() || id->second.empty())
            {
                return std::unexpected(HostIdentityError::Malformed);
            }

            HostIdentitySnapshot snapshot;
            snapshot.platform_family = "linux";
            snapshot.distribution_id = id->second;
            snapshot.distribution_name = values.contains("NAME")
                ? values.at("NAME")
                : snapshot.distribution_id;
            snapshot.version_id = values.contains("VERSION_ID")
                ? values.at("VERSION_ID")
                : std::string{};
            snapshot.pretty_name = values.contains("PRETTY_NAME")
                ? values.at("PRETTY_NAME")
                : snapshot.distribution_name;
            snapshot.id_like = values.contains("ID_LIKE")
                ? values.at("ID_LIKE")
                : std::string{};

            std::error_code marker_error;
            const auto marker_status = std::filesystem::symlink_status(
                "/etc/sovereign-release", marker_error);
            snapshot.sovereign_release_marker_present = !marker_error &&
                std::filesystem::is_regular_file(marker_status);

            return snapshot;
        }
        catch (...)
        {
            return std::unexpected(HostIdentityError::Unavailable);
        }
    }
};

} // namespace

std::shared_ptr<const HostIdentityProvider>
CreateNativeHostIdentityProvider()
{
    return std::make_shared<LinuxHostIdentityProvider>();
}

} // namespace sovereign::platform
