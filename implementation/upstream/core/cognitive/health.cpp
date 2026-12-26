#include "health.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <unordered_set>

namespace sovereign::cognitive
{
namespace
{
constexpr char kFileName[] = "health.dat";
constexpr char kFileHeaderV1[] = "SOVEREIGN_HEALTH_V1";
constexpr char kFileHeader[] = "SOVEREIGN_HEALTH_V2";

std::string HexEncode(const std::string& value)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string encoded;
    encoded.reserve(value.size() * 2);
    for (const unsigned char byte : value)
    {
        encoded.push_back(kHex[byte >> 4]);
        encoded.push_back(kHex[byte & 0x0F]);
    }
    return encoded;
}

bool HexDecode(const std::string& encoded, std::string& value)
{
    if (encoded.size() % 2 != 0)
        return false;

    auto nibble = [](char ch) -> int {
        if (ch >= '0' && ch <= '9')
            return ch - '0';
        if (ch >= 'a' && ch <= 'f')
            return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F')
            return ch - 'A' + 10;
        return -1;
    };

    value.clear();
    value.reserve(encoded.size() / 2);
    for (std::size_t index = 0; index < encoded.size(); index += 2)
    {
        const int hi = nibble(encoded[index]);
        const int lo = nibble(encoded[index + 1]);
        if (hi < 0 || lo < 0)
            return false;
        value.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

bool SplitFields(const std::string& line, std::vector<std::string>& fields)
{
    fields.clear();
    std::size_t start = 0;
    while (true)
    {
        const auto separator = line.find('|', start);
        if (separator == std::string::npos)
        {
            fields.push_back(line.substr(start));
            return true;
        }
        fields.push_back(line.substr(start, separator - start));
        start = separator + 1;
    }
}

bool ParseUnsigned(const std::string& text, std::uint64_t& value)
{
    if (text.empty())
        return false;
    try
    {
        std::size_t parsed = 0;
        value = std::stoull(text, &parsed);
        return parsed == text.size();
    }
    catch (...)
    {
        return false;
    }
}

bool ParseDouble(const std::string& text, double& value)
{
    if (text.empty())
        return false;
    try
    {
        std::size_t parsed = 0;
        value = std::stod(text, &parsed);
        return parsed == text.size() && std::isfinite(value);
    }
    catch (...)
    {
        return false;
    }
}

std::string SignalKey(const std::string& owner, const std::string& signal)
{
    return owner + '\0' + signal;
}
} // namespace

bool HealthEngine::IsSupportedSignal(const std::string& signal)
{
    return signal == "heart_rate" || signal == "sleep" || signal == "activity";
}

bool HealthEngine::IsValidReading(const HealthSignal& signal)
{
    return IsSupportedSignal(signal.name) && std::isfinite(signal.value);
}

HealthError HealthEngine::Open(const std::filesystem::path& directory)
{
    std::lock_guard lock(mutex_);
    if (directory.empty())
        return HealthError::InvalidArgument;

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
        return HealthError::StorageFailure;

    directory_ = directory;
    opt_ins_.clear();
    retention_policies_.clear();
    readings_.clear();
    const auto file = directory_ / kFileName;
    if (std::filesystem::exists(file, ec))
    {
        if (ec)
            return HealthError::StorageFailure;
        open_ = true;
        if (!LoadLocked())
        {
            open_ = false;
            opt_ins_.clear();
            readings_.clear();
            return HealthError::StorageFailure;
        }
        return HealthError::Ok;
    }
    if (ec)
        return HealthError::StorageFailure;

    open_ = true;
    if (!SaveLocked())
    {
        open_ = false;
        return HealthError::StorageFailure;
    }
    return HealthError::Ok;
}

HealthError HealthEngine::OptIn(const std::string& owner, const std::string& signal)
{
    if (owner.empty())
        return HealthError::InvalidArgument;
    if (!IsSupportedSignal(signal))
        return HealthError::UnsupportedSignal;

    std::lock_guard lock(mutex_);
    if (!open_)
        return HealthError::NotOpen;

    const auto found = std::find(opt_ins_.begin(), opt_ins_.end(), std::make_pair(owner, signal));
    if (found != opt_ins_.end())
        return HealthError::Ok;

    opt_ins_.emplace_back(owner, signal);
    if (!SaveLocked())
    {
        opt_ins_.pop_back();
        return HealthError::StorageFailure;
    }
    return HealthError::Ok;
}

HealthError HealthEngine::OptOut(const std::string& owner, const std::string& signal)
{
    if (owner.empty())
        return HealthError::InvalidArgument;
    if (!IsSupportedSignal(signal))
        return HealthError::UnsupportedSignal;

    std::lock_guard lock(mutex_);
    if (!open_)
        return HealthError::NotOpen;

    const auto found = std::find(opt_ins_.begin(), opt_ins_.end(), std::make_pair(owner, signal));
    if (found == opt_ins_.end())
        return HealthError::NotFound;

    const auto previous_opt_ins = opt_ins_;
    const auto previous_readings = readings_;
    opt_ins_.erase(found);
    std::erase_if(readings_, [&](const Reading& reading) {
        return reading.owner == owner && reading.signal.name == signal;
    });
    if (!SaveLocked())
    {
        opt_ins_ = previous_opt_ins;
        readings_ = previous_readings;
        return HealthError::StorageFailure;
    }
    return HealthError::Ok;
}

HealthError HealthEngine::SetRetention(
    const std::string& owner,
    std::uint64_t retention_seconds)
{
    if (owner.empty())
        return HealthError::InvalidArgument;

    std::lock_guard lock(mutex_);
    if (!open_)
        return HealthError::NotOpen;

    const auto found = std::find_if(
        retention_policies_.begin(),
        retention_policies_.end(),
        [&](const auto& entry) { return entry.first == owner; });
    const auto previous_policies = retention_policies_;
    if (found == retention_policies_.end())
        retention_policies_.emplace_back(owner, RetentionPolicy{true, retention_seconds});
    else
        found->second = RetentionPolicy{true, retention_seconds};

    if (!SaveLocked())
    {
        retention_policies_ = previous_policies;
        return HealthError::StorageFailure;
    }
    return HealthError::Ok;
}

HealthResult<void> HealthEngine::AddReading(
    const std::string& owner,
    const HealthSignal& signal)
{
    HealthResult<void> result;
    if (owner.empty())
    {
        result.error = HealthError::InvalidArgument;
        return result;
    }
    if (!IsSupportedSignal(signal.name))
    {
        result.error = HealthError::UnsupportedSignal;
        return result;
    }
    if (!IsValidReading(signal))
    {
        result.error = HealthError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = HealthError::NotOpen;
        return result;
    }
    if (std::find(opt_ins_.begin(), opt_ins_.end(), std::make_pair(owner, signal.name)) ==
        opt_ins_.end())
    {
        result.error = HealthError::NotOptedIn;
        return result;
    }

    readings_.push_back({owner, signal});
    if (!SaveLocked())
    {
        readings_.pop_back();
        result.error = HealthError::StorageFailure;
    }
    return result;
}

HealthResult<HealthNotice> HealthEngine::Compare(
    const std::string& owner,
    const HealthSignal& signal) const
{
    HealthResult<HealthNotice> result;
    if (owner.empty())
    {
        result.error = HealthError::InvalidArgument;
        return result;
    }
    if (!IsSupportedSignal(signal.name))
    {
        result.error = HealthError::UnsupportedSignal;
        return result;
    }
    if (!IsValidReading(signal))
    {
        result.error = HealthError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = HealthError::NotOpen;
        return result;
    }
    if (std::find(opt_ins_.begin(), opt_ins_.end(), std::make_pair(owner, signal.name)) ==
        opt_ins_.end())
    {
        result.error = HealthError::NotOptedIn;
        return result;
    }

    long double total = 0.0;
    std::size_t count = 0;
    for (const auto& reading : readings_)
    {
        if (reading.owner == owner && reading.signal.name == signal.name)
        {
            total += reading.signal.value;
            ++count;
        }
    }

    result.value.warn_only = true;
    result.value.text =
        "Personal baseline notice: " + signal.name + " differs from your recent baseline.";
    if (count == 0)
    {
        result.value.baseline_delta = 0.0;
        return result;
    }

    const long double baseline = total / static_cast<long double>(count);
    result.value.baseline_delta = static_cast<double>(
        static_cast<long double>(signal.value) - baseline);
    return result;
}

HealthResult<HealthNotice> HealthEngine::WarnOnlyNotice(
    const std::string& owner,
    const HealthSignal& signal) const
{
    return Compare(owner, signal);
}

HealthResult<std::uint32_t> HealthEngine::PurgeOwner(const std::string& owner)
{
    HealthResult<std::uint32_t> result;
    if (owner.empty())
    {
        result.error = HealthError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = HealthError::NotOpen;
        return result;
    }

    const auto previous_opt_ins = opt_ins_;
    const auto previous_retention_policies = retention_policies_;
    const auto previous_readings = readings_;
    for (const auto& entry : opt_ins_)
    {
        if (entry.first == owner && result.value < std::numeric_limits<std::uint32_t>::max())
            ++result.value;
    }
    for (const auto& entry : retention_policies_)
    {
        if (entry.first == owner && result.value < std::numeric_limits<std::uint32_t>::max())
            ++result.value;
    }
    for (const auto& reading : readings_)
    {
        if (reading.owner == owner && result.value < std::numeric_limits<std::uint32_t>::max())
            ++result.value;
    }
    std::erase_if(opt_ins_, [&](const auto& entry) { return entry.first == owner; });
    std::erase_if(retention_policies_, [&](const auto& entry) { return entry.first == owner; });
    std::erase_if(readings_, [&](const Reading& reading) { return reading.owner == owner; });

    if (result.value != 0 && !SaveLocked())
    {
        opt_ins_ = previous_opt_ins;
        retention_policies_ = previous_retention_policies;
        readings_ = previous_readings;
        result.value = 0;
        result.error = HealthError::StorageFailure;
    }
    return result;
}

HealthResult<std::uint32_t> HealthEngine::PurgeExpired(std::uint64_t now)
{
    HealthResult<std::uint32_t> result;
    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = HealthError::NotOpen;
        return result;
    }

    const auto previous_readings = readings_;
    const auto expired = [&](const Reading& reading) {
        const auto policy = std::find_if(
            retention_policies_.begin(),
            retention_policies_.end(),
            [&](const auto& entry) {
                return entry.first == reading.owner && entry.second.owner_configured;
            });
        if (policy == retention_policies_.end() || now < reading.signal.unix_seconds)
            return false;
        return now - reading.signal.unix_seconds >= policy->second.retention_seconds;
    };
    const auto removed = std::erase_if(readings_, expired);
    result.value = static_cast<std::uint32_t>(std::min<std::size_t>(
        removed, std::numeric_limits<std::uint32_t>::max()));

    if (removed != 0 && !SaveLocked())
    {
        readings_ = previous_readings;
        result.value = 0;
        result.error = HealthError::StorageFailure;
    }
    return result;
}

HealthError HealthEngine::Save() const
{
    std::lock_guard lock(mutex_);
    if (!open_)
        return HealthError::NotOpen;
    return SaveLocked() ? HealthError::Ok : HealthError::StorageFailure;
}

bool HealthEngine::LoadLocked()
{
    std::ifstream input(directory_ / kFileName, std::ios::binary);
    if (!input)
        return false;

    std::string line;
    if (!std::getline(input, line))
        return false;
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    const bool version_one = line == kFileHeaderV1;
    if (!version_one && line != kFileHeader)
        return false;

    std::vector<std::pair<std::string, std::string>> loaded_opt_ins;
    std::vector<std::pair<std::string, RetentionPolicy>> loaded_retention_policies;
    std::vector<Reading> loaded_readings;
    std::unordered_set<std::string> opt_in_keys;
    std::unordered_set<std::string> retention_owner_keys;
    while (std::getline(input, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;

        std::vector<std::string> fields;
        if (!SplitFields(line, fields))
            return false;

        if (fields.size() == 3 && fields[0] == "O")
        {
            std::string owner;
            std::string signal;
            if (!HexDecode(fields[1], owner) || !HexDecode(fields[2], signal) ||
                owner.empty() || !IsSupportedSignal(signal) ||
                !opt_in_keys.insert(SignalKey(owner, signal)).second)
                return false;
            loaded_opt_ins.emplace_back(std::move(owner), std::move(signal));
        }
        else if (!version_one && fields.size() == 3 && fields[0] == "P")
        {
            std::string owner;
            std::uint64_t retention_seconds = 0;
            if (!HexDecode(fields[1], owner) || owner.empty() ||
                !ParseUnsigned(fields[2], retention_seconds) ||
                !retention_owner_keys.insert(owner).second)
                return false;
            loaded_retention_policies.emplace_back(
                std::move(owner), RetentionPolicy{true, retention_seconds});
        }
        else if (fields.size() == 5 && fields[0] == "R")
        {
            Reading reading;
            if (!HexDecode(fields[1], reading.owner) ||
                !HexDecode(fields[2], reading.signal.name) ||
                !ParseDouble(fields[3], reading.signal.value) ||
                !ParseUnsigned(fields[4], reading.signal.unix_seconds) ||
                reading.owner.empty() || !IsValidReading(reading.signal) ||
                !opt_in_keys.contains(SignalKey(reading.owner, reading.signal.name)))
                return false;
            loaded_readings.push_back(std::move(reading));
        }
        else
        {
            return false;
        }
    }
    if (input.bad())
        return false;

    opt_ins_ = std::move(loaded_opt_ins);
    retention_policies_ = std::move(loaded_retention_policies);
    readings_ = std::move(loaded_readings);
    return true;
}

bool HealthEngine::SaveLocked() const
{
    std::ofstream output(directory_ / kFileName, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;

    output << kFileHeader << '\n';
    for (const auto& [owner, signal] : opt_ins_)
        output << "O|" << HexEncode(owner) << '|' << HexEncode(signal) << '\n';
    for (const auto& [owner, policy] : retention_policies_)
    {
        if (policy.owner_configured)
            output << "P|" << HexEncode(owner) << '|' << policy.retention_seconds << '\n';
    }
    for (const auto& reading : readings_)
    {
        output << "R|" << HexEncode(reading.owner) << '|'
               << HexEncode(reading.signal.name) << '|'
               << std::setprecision(std::numeric_limits<double>::max_digits10)
               << reading.signal.value << '|'
               << reading.signal.unix_seconds << '\n';
    }
    output.flush();
    if (!output)
        return false;
    output.close();
    return !output.fail();
}

} // namespace sovereign::cognitive
