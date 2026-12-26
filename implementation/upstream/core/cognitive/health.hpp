#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace sovereign::cognitive
{

struct HealthSignal
{
    std::string name;
    double value{0.0};
    std::uint64_t unix_seconds{0};
};

struct HealthNotice
{
    bool warn_only{true};
    double baseline_delta{0.0};
    std::string text;
};

struct RetentionPolicy
{
    bool owner_configured{false};
    std::uint64_t retention_seconds{0};
};

enum class HealthError : std::uint8_t
{
    Ok = 0,
    InvalidArgument,
    UnsupportedSignal,
    NotOptedIn,
    NotFound,
    NotOpen,
    StorageFailure
};

template <typename T>
struct HealthResult
{
    HealthError error{HealthError::Ok};
    T value{};

    [[nodiscard]] bool Ok() const noexcept
    {
        return error == HealthError::Ok;
    }
};

template <>
struct HealthResult<void>
{
    HealthError error{HealthError::Ok};

    [[nodiscard]] bool Ok() const noexcept
    {
        return error == HealthError::Ok;
    }
};

class HealthEngine
{
public:
    HealthError Open(const std::filesystem::path& directory);
    HealthError OptIn(const std::string& owner, const std::string& signal);
    HealthError OptOut(const std::string& owner, const std::string& signal);
    HealthError SetRetention(const std::string& owner, std::uint64_t retention_seconds);
    HealthResult<void> AddReading(const std::string& owner, const HealthSignal& signal);
    HealthResult<HealthNotice> Compare(
        const std::string& owner,
        const HealthSignal& signal) const;
    HealthResult<HealthNotice> WarnOnlyNotice(
        const std::string& owner,
        const HealthSignal& signal) const;
    HealthResult<std::uint32_t> PurgeOwner(const std::string& owner);
    HealthResult<std::uint32_t> PurgeExpired(std::uint64_t now);
    HealthError Save() const;

private:
    struct Reading
    {
        std::string owner;
        HealthSignal signal;
    };

    static bool IsSupportedSignal(const std::string& signal);
    static bool IsValidReading(const HealthSignal& signal);
    bool LoadLocked();
    bool SaveLocked() const;

    mutable std::mutex mutex_;
    bool open_{false};
    std::filesystem::path directory_;
    std::vector<std::pair<std::string, std::string>> opt_ins_;
    std::vector<std::pair<std::string, RetentionPolicy>> retention_policies_;
    std::vector<Reading> readings_;
};

} // namespace sovereign::cognitive
