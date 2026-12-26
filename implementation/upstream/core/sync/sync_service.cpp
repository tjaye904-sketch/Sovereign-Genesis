#include "sync_service.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <set>
#include <string_view>
#include <system_error>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace sovereign::sync
{
namespace
{
constexpr std::size_t kMaximumJournalBytes = 16U * 1024U * 1024U;
constexpr std::size_t kMaximumEntries = 100000U;
constexpr std::size_t kMaximumChannelBytes = 128U;
constexpr std::size_t kMaximumPayloadRefBytes = 4096U;

std::string Hex(const std::array<std::uint8_t, 16>& bytes)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string output(32, '0');
    for (std::size_t i = 0; i < bytes.size(); ++i)
    {
        output[i * 2] = digits[(bytes[i] >> 4U) & 0x0fU];
        output[i * 2 + 1] = digits[bytes[i] & 0x0fU];
    }
    return output;
}

bool Unhex(std::string_view input, std::array<std::uint8_t, 16>& output)
{
    if (input.size() != 32)
        return false;
    const auto nibble = [](char value) -> int {
        if (value >= '0' && value <= '9') return value - '0';
        if (value >= 'a' && value <= 'f') return value - 'a' + 10;
        if (value >= 'A' && value <= 'F') return value - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < output.size(); ++i)
    {
        const int high = nibble(input[i * 2]);
        const int low = nibble(input[i * 2 + 1]);
        if (high < 0 || low < 0)
            return false;
        output[i] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return true;
}

bool IsZero(const std::array<std::uint8_t, 16>& bytes)
{
    return std::all_of(bytes.begin(), bytes.end(),
        [](std::uint8_t value) { return value == 0; });
}

std::string Escape(std::string_view input)
{
    std::string output;
    output.reserve(input.size());
    for (const char value : input)
    {
        if (value == '|' || value == '\\')
        {
            output.push_back('\\');
            output.push_back(value);
        }
        else if (value == '\n')
        {
            output += "\\n";
        }
        else
        {
            output.push_back(value);
        }
    }
    return output;
}

bool Unescape(std::string_view input, std::string& output)
{
    output.clear();
    output.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        if (input[i] != '\\')
        {
            output.push_back(input[i]);
            continue;
        }
        if (++i >= input.size())
            return false;
        if (input[i] == 'n')
            output.push_back('\n');
        else if (input[i] == '|' || input[i] == '\\')
            output.push_back(input[i]);
        else
            return false;
    }
    return true;
}

bool ParseUnsigned(std::string_view input, std::uint64_t& output)
{
    if (input.empty())
        return false;
    const auto parsed = std::from_chars(input.data(), input.data() + input.size(), output);
    return parsed.ec == std::errc{} && parsed.ptr == input.data() + input.size();
}

bool SplitRecord(std::string_view line, std::array<std::string_view, 6>& fields)
{
    std::size_t field = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < line.size(); ++i)
    {
        if (line[i] == '\\')
        {
            if (++i >= line.size())
                return false;
            if (line[i] != 'n' && line[i] != '|' && line[i] != '\\')
                return false;
            continue;
        }
        if (line[i] == '|')
        {
            if (field >= fields.size() - 1)
                return false;
            fields[field++] = line.substr(start, i - start);
            start = i + 1;
        }
    }
    if (field != fields.size() - 1)
        return false;
    fields[field] = line.substr(start);
    return true;
}

bool ParseEntry(std::string_view line, SyncEntry& entry)
{
    std::array<std::string_view, 6> fields{};
    if (!SplitRecord(line, fields) ||
        !Unhex(fields[0], entry.id.bytes) ||
        !Unhex(fields[1], entry.actor.bytes) ||
        IsZero(entry.id.bytes) || IsZero(entry.actor.bytes))
        return false;

    std::uint64_t direction = 0;
    std::uint64_t timestamp = 0;
    if (!ParseUnsigned(fields[2], direction) ||
        (direction != static_cast<std::uint64_t>(SyncDirection::Export) &&
         direction != static_cast<std::uint64_t>(SyncDirection::Import)) ||
        !ParseUnsigned(fields[5], timestamp) || timestamp == 0)
        return false;

    if (!Unescape(fields[3], entry.channel) ||
        !Unescape(fields[4], entry.payload_ref) ||
        entry.channel.empty() || entry.channel.size() > kMaximumChannelBytes ||
        entry.payload_ref.empty() || entry.payload_ref.size() > kMaximumPayloadRefBytes)
        return false;

    entry.direction = static_cast<SyncDirection>(direction);
    entry.created_unix_seconds = timestamp;
    return true;
}

bool SerializeEntries(const std::vector<SyncEntry>& entries, std::string& output)
{
    output.clear();
    output.reserve(entries.size() * 128U);
    for (const auto& entry : entries)
    {
        if (IsZero(entry.id.bytes) || IsZero(entry.actor.bytes) ||
            (entry.direction != SyncDirection::Export &&
             entry.direction != SyncDirection::Import) ||
            entry.channel.empty() || entry.channel.size() > kMaximumChannelBytes ||
            entry.payload_ref.empty() || entry.payload_ref.size() > kMaximumPayloadRefBytes ||
            entry.created_unix_seconds == 0)
            return false;
        output += Hex(entry.id.bytes) + "|" + Hex(entry.actor.bytes) + "|" +
            std::to_string(static_cast<unsigned int>(entry.direction)) + "|" +
            Escape(entry.channel) + "|" + Escape(entry.payload_ref) + "|" +
            std::to_string(entry.created_unix_seconds) + "\n";
        if (output.size() > kMaximumJournalBytes)
            return false;
    }
    return true;
}

#ifndef _WIN32
bool WriteAll(int fd, std::string_view value)
{
    std::size_t offset = 0;
    while (offset < value.size())
    {
        const auto count = ::write(fd, value.data() + offset, value.size() - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return false;
        offset += static_cast<std::size_t>(count);
    }
    return true;
}

bool SyncDirectory(const std::filesystem::path& directory)
{
    const int fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return false;
    const bool synced = ::fsync(fd) == 0;
    const bool closed = ::close(fd) == 0;
    return synced && closed;
}
#endif

} // namespace

SyncService::SyncService(common::SecureRandomBytesProvider random_bytes_provider)
    : random_bytes_provider_(random_bytes_provider)
{
}

Result<SyncEntryId> SyncService::NewId() const
{
    Result<SyncEntryId> result;
    if (!common::FillSecureRandomBytes(result.value.bytes, random_bytes_provider_))
        result.error = SyncError::EntropyUnavailable;
    return result;
}

std::uint64_t SyncService::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

SyncError SyncService::Open(const std::filesystem::path& directory)
{
    std::lock_guard lock(mutex_);
    open_ = false;
    entries_.clear();
    if (directory.empty())
        return SyncError::InvalidArgument;

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
        return SyncError::StorageFailure;

    const auto status = std::filesystem::symlink_status(directory, ec);
    if (ec || !std::filesystem::is_directory(status) ||
        std::filesystem::is_symlink(status))
        return SyncError::StorageFailure;

#ifndef _WIN32
    const int directory_fd = ::open(directory.c_str(),
        O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory_fd < 0)
        return SyncError::StorageFailure;
    struct stat directory_metadata{};
    const bool directory_safe = ::fstat(directory_fd, &directory_metadata) == 0 &&
        S_ISDIR(directory_metadata.st_mode) && directory_metadata.st_uid == ::geteuid() &&
        ::fchmod(directory_fd, S_IRWXU) == 0;
    const bool directory_closed = ::close(directory_fd) == 0;
    if (!directory_safe || !directory_closed)
        return SyncError::StorageFailure;
#else
    std::filesystem::permissions(directory,
        std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace, ec);
    if (ec)
        return SyncError::StorageFailure;
#endif

    directory_ = directory;
    const auto loaded = Load();
    if (loaded != SyncError::Ok)
    {
        entries_.clear();
        directory_.clear();
        return loaded;
    }
    open_ = true;
    return SyncError::Ok;
}

void SyncService::Close() noexcept
{
    std::lock_guard lock(mutex_);
    open_ = false;
    entries_.clear();
    directory_.clear();
}

SyncError SyncService::Load()
{
    const auto path = directory_ / "sync_journal.dat";
    std::error_code ec;
    const auto path_status = std::filesystem::symlink_status(path, ec);
    if (!ec && path_status.type() == std::filesystem::file_type::not_found)
        return SyncError::Ok;
    if (ec == std::errc::no_such_file_or_directory)
        return SyncError::Ok;
    if (ec || std::filesystem::is_symlink(path_status) ||
        !std::filesystem::is_regular_file(path_status))
        return SyncError::StorageFailure;

    std::string contents;
#ifndef _WIN32
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        return SyncError::StorageFailure;
    struct stat metadata{};
    bool safe = ::fstat(fd, &metadata) == 0 && S_ISREG(metadata.st_mode) &&
        metadata.st_uid == ::geteuid() && metadata.st_nlink == 1 && metadata.st_size >= 0 &&
        static_cast<std::uint64_t>(metadata.st_size) <= kMaximumJournalBytes;
    if (safe && ::fchmod(fd, S_IRUSR | S_IWUSR) != 0)
        safe = false;
    if (safe)
    {
        contents.resize(static_cast<std::size_t>(metadata.st_size));
        std::size_t offset = 0;
        while (offset < contents.size())
        {
            const auto count = ::read(fd, contents.data() + offset, contents.size() - offset);
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
            {
                safe = false;
                break;
            }
            offset += static_cast<std::size_t>(count);
        }
    }
    const bool closed = ::close(fd) == 0;
    if (!safe || !closed)
        return SyncError::StorageFailure;
#else
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > kMaximumJournalBytes)
        return SyncError::StorageFailure;
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return SyncError::StorageFailure;
    contents.assign(std::istreambuf_iterator<char>(input), {});
    if (input.bad())
        return SyncError::StorageFailure;
#endif

    if (contents.empty())
        return SyncError::Ok;
    if (contents.back() != '\n')
        return SyncError::StorageFailure;

    std::set<std::string> identifiers;
    std::size_t start = 0;
    while (start < contents.size())
    {
        const auto end = contents.find('\n', start);
        if (end == std::string::npos || end == start ||
            entries_.size() >= kMaximumEntries)
            return SyncError::StorageFailure;
        SyncEntry entry;
        if (!ParseEntry(std::string_view(contents).substr(start, end - start), entry) ||
            !identifiers.insert(Hex(entry.id.bytes)).second)
            return SyncError::StorageFailure;
        entries_.push_back(std::move(entry));
        start = end + 1;
    }
    return SyncError::Ok;
}

SyncError SyncService::Save(bool* published) const
{
    if (published != nullptr)
        *published = false;
    std::string contents;
    if (entries_.size() > kMaximumEntries ||
        !SerializeEntries(entries_, contents))
        return SyncError::StorageFailure;

    const auto path = directory_ / "sync_journal.dat";
#ifndef _WIN32
    auto temporary_id = NewId();
    if (!temporary_id.Ok())
        return SyncError::EntropyUnavailable;
    const auto temporary = directory_ / (".sync_journal.tmp-" + Hex(temporary_id.value.bytes));
    const int fd = ::open(temporary.c_str(),
        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
        S_IRUSR | S_IWUSR);
    if (fd < 0)
        return SyncError::StorageFailure;

    bool written = WriteAll(fd, contents) && ::fsync(fd) == 0;
    if (::close(fd) != 0)
        written = false;
    if (!written)
    {
        (void)::unlink(temporary.c_str());
        return SyncError::StorageFailure;
    }

    if (::rename(temporary.c_str(), path.c_str()) != 0)
    {
        (void)::unlink(temporary.c_str());
        return SyncError::StorageFailure;
    }
    if (published != nullptr)
        *published = true;
    if (!SyncDirectory(directory_))
        return SyncError::StorageFailure;
    return SyncError::Ok;
#else
    auto temporary_id = NewId();
    if (!temporary_id.Ok())
        return SyncError::EntropyUnavailable;
    const auto suffix = Hex(temporary_id.value.bytes);
    const std::wstring wide_suffix(suffix.begin(), suffix.end());
    const auto temporary = directory_ / (L".sync_journal.tmp-" + wide_suffix);
    HANDLE file = ::CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return SyncError::StorageFailure;
    bool written = true;
    std::size_t offset = 0;
    while (offset < contents.size())
    {
        const auto remaining = contents.size() - offset;
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, MAXDWORD));
        DWORD count = 0;
        if (!::WriteFile(file, contents.data() + offset, chunk, &count, nullptr) || count == 0)
        {
            written = false;
            break;
        }
        offset += count;
    }
    if (written && !::FlushFileBuffers(file))
        written = false;
    if (!::CloseHandle(file))
        written = false;
    if (!written)
    {
        (void)::DeleteFileW(temporary.c_str());
        return SyncError::StorageFailure;
    }
    if (!::MoveFileExW(temporary.c_str(), path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        (void)::DeleteFileW(temporary.c_str());
        return SyncError::StorageFailure;
    }
    if (published != nullptr)
        *published = true;
    return SyncError::Ok;
#endif
}

Result<SyncEntryId> SyncService::Append(const SyncEntry& entry)
{
    Result<SyncEntryId> result;
    if (!open_)
    {
        result.error = SyncError::StorageFailure;
        return result;
    }
    if (entries_.size() >= kMaximumEntries)
    {
        result.error = SyncError::StorageFailure;
        return result;
    }
    entries_.push_back(entry);
    bool published = false;
    const auto saved = Save(&published);
    if (saved != SyncError::Ok)
    {
        if (!published)
            entries_.pop_back();
        else
            open_ = false; // Publication occurred; require a fresh verified reload.
        result.error = saved;
        return result;
    }
    result.value = entry.id;
    return result;
}

Result<SyncEntryId> SyncService::RecordExport(
    const PrincipalId& actor,
    const std::string& channel,
    const std::string& payload_ref)
{
    std::lock_guard lock(mutex_);
    Result<SyncEntryId> result;
    if (channel.empty() || channel.size() > kMaximumChannelBytes ||
        payload_ref.empty() || payload_ref.size() > kMaximumPayloadRefBytes ||
        IsZero(actor.bytes))
    {
        result.error = SyncError::InvalidArgument;
        return result;
    }
    auto generated_id = NewId();
    if (!generated_id.Ok())
    {
        result.error = generated_id.error;
        return result;
    }
    SyncEntry entry;
    entry.id = generated_id.value;
    entry.actor = actor;
    entry.direction = SyncDirection::Export;
    entry.channel = channel;
    entry.payload_ref = payload_ref;
    entry.created_unix_seconds = Now();
    return Append(entry);
}

Result<SyncEntryId> SyncService::RecordImport(
    const PrincipalId& actor,
    const std::string& channel,
    const std::string& payload_ref)
{
    std::lock_guard lock(mutex_);
    Result<SyncEntryId> result;
    if (channel.empty() || channel.size() > kMaximumChannelBytes ||
        payload_ref.empty() || payload_ref.size() > kMaximumPayloadRefBytes ||
        IsZero(actor.bytes))
    {
        result.error = SyncError::InvalidArgument;
        return result;
    }
    auto generated_id = NewId();
    if (!generated_id.Ok())
    {
        result.error = generated_id.error;
        return result;
    }
    SyncEntry entry;
    entry.id = generated_id.value;
    entry.actor = actor;
    entry.direction = SyncDirection::Import;
    entry.channel = channel;
    entry.payload_ref = payload_ref;
    entry.created_unix_seconds = Now();
    return Append(entry);
}

Result<std::vector<SyncEntry>> SyncService::List() const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<SyncEntry>> result;
    if (!open_)
    {
        result.error = SyncError::StorageFailure;
        return result;
    }
    result.value = entries_;
    return result;
}

} // namespace sovereign::sync
