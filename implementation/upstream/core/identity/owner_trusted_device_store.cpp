#include "owner_trusted_device_store.hpp"
#include "../common/secure_random.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <string_view>
#include <system_error>
#include <utility>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/evp.h>

namespace sovereign::identity
{
namespace
{
constexpr std::string_view kMagic = "SOTDV002";
constexpr std::uint32_t kVersion = 2;
constexpr std::size_t kPublicKeyBytes = 32;
constexpr std::size_t kPrincipalIdBytes = 16;
constexpr std::size_t kMaximumRecordBytes =
    8 + 4 + 4 + 128 + kPrincipalIdBytes + 8 + kPublicKeyBytes;

void AppendU32(std::vector<std::uint8_t>& output, std::uint32_t value)
{
    output.push_back(static_cast<std::uint8_t>(value >> 24U));
    output.push_back(static_cast<std::uint8_t>(value >> 16U));
    output.push_back(static_cast<std::uint8_t>(value >> 8U));
    output.push_back(static_cast<std::uint8_t>(value));
}

void AppendU64(std::vector<std::uint8_t>& output, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8)
        output.push_back(static_cast<std::uint8_t>(value >> shift));
}

bool ReadU32(const std::vector<std::uint8_t>& input, std::size_t& offset,
    std::uint32_t& value)
{
    if (offset > input.size() || input.size() - offset < 4)
        return false;
    value = (static_cast<std::uint32_t>(input[offset]) << 24U) |
        (static_cast<std::uint32_t>(input[offset + 1]) << 16U) |
        (static_cast<std::uint32_t>(input[offset + 2]) << 8U) |
        static_cast<std::uint32_t>(input[offset + 3]);
    offset += 4;
    return true;
}

bool ReadU64(const std::vector<std::uint8_t>& input, std::size_t& offset,
    std::uint64_t& value)
{
    if (offset > input.size() || input.size() - offset < 8)
        return false;
    value = 0;
    for (int i = 0; i < 8; ++i)
        value = (value << 8U) | input[offset++];
    return true;
}

std::string DigestHex(const std::string& input)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(input.data(), input.size(), digest.data(), &size,
            EVP_sha256(), nullptr) != 1 || size != 32)
        return {};
    static constexpr char digits[] = "0123456789abcdef";
    std::string output;
    output.reserve(64);
    for (unsigned int i = 0; i < size; ++i)
    {
        output.push_back(digits[digest[i] >> 4U]);
        output.push_back(digits[digest[i] & 0x0fU]);
    }
    return output;
}

bool NonZeroKey(const std::array<std::uint8_t, 32>& key)
{
    return std::any_of(key.begin(), key.end(), [](std::uint8_t value) {
        return value != 0;
    });
}

bool WriteAll(int fd, const std::uint8_t* bytes, std::size_t size)
{
    std::size_t offset = 0;
    while (offset < size)
    {
        const auto written = ::write(fd, bytes + offset, size - offset);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
            return false;
        offset += static_cast<std::size_t>(written);
    }
    return true;
}

bool ReadAll(int fd, std::vector<std::uint8_t>& output, std::size_t size)
{
    output.assign(size, 0);
    std::size_t offset = 0;
    while (offset < size)
    {
        const auto count = ::read(fd, output.data() + offset, size - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return false;
        offset += static_cast<std::size_t>(count);
    }
    return true;
}

std::vector<std::uint8_t> Serialize(const OwnerTrustedDeviceRecord& record)
{
    std::vector<std::uint8_t> output;
    output.reserve(8 + 4 + 4 + record.credential_id.size() + kPrincipalIdBytes + 8 + kPublicKeyBytes);
    output.insert(output.end(), kMagic.begin(), kMagic.end());
    AppendU32(output, kVersion);
    AppendU32(output, static_cast<std::uint32_t>(record.credential_id.size()));
    output.insert(output.end(), record.credential_id.begin(), record.credential_id.end());
    output.insert(output.end(), record.owner_principal_id.bytes.begin(),
        record.owner_principal_id.bytes.end());
    AppendU64(output, record.created_unix_seconds);
    output.insert(output.end(), record.public_key.begin(), record.public_key.end());
    return output;
}

bool Deserialize(const std::vector<std::uint8_t>& input,
    OwnerTrustedDeviceRecord& output)
{
    if (input.size() < 8 + 4 + 4 + 1 + kPrincipalIdBytes + 8 + kPublicKeyBytes ||
        input.size() > kMaximumRecordBytes ||
        !std::equal(kMagic.begin(), kMagic.end(), input.begin()))
        return false;
    std::size_t offset = kMagic.size();
    std::uint32_t version = 0;
    std::uint32_t id_size = 0;
    OwnerTrustedDeviceRecord record;
    if (!ReadU32(input, offset, version) || version != kVersion ||
        !ReadU32(input, offset, id_size) || id_size == 0 || id_size > 128 ||
        input.size() - offset < id_size)
        return false;
    record.credential_id.assign(
        reinterpret_cast<const char*>(input.data() + offset), id_size);
    offset += id_size;
    if (input.size() - offset < record.owner_principal_id.bytes.size())
        return false;
    std::copy_n(input.begin() + static_cast<std::ptrdiff_t>(offset),
        record.owner_principal_id.bytes.size(), record.owner_principal_id.bytes.begin());
    offset += record.owner_principal_id.bytes.size();
    if (sovereign::IsNil(record.owner_principal_id) ||
        !ReadU64(input, offset, record.created_unix_seconds) ||
        record.created_unix_seconds == 0 ||
        input.size() - offset != record.public_key.size())
        return false;
    std::copy_n(input.begin() + static_cast<std::ptrdiff_t>(offset),
        record.public_key.size(), record.public_key.begin());
    if (!NonZeroKey(record.public_key))
        return false;
    output = std::move(record);
    return true;
}

} // namespace

OwnerTrustedDeviceStore::OwnerTrustedDeviceStore(std::filesystem::path directory)
    : directory_(std::move(directory))
{
}

bool OwnerTrustedDeviceStore::ValidCredentialId(const std::string& value)
{
    if (value.empty() || value.size() > 128 ||
        value.find("..") != std::string::npos)
        return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.';
    });
}

std::string OwnerTrustedDeviceStore::FileName(const std::string& credential_id)
{
    const auto digest = DigestHex(credential_id);
    return digest.empty() ? std::string{} : digest + ".otd";
}

IdentityError OwnerTrustedDeviceStore::Open()
{
    std::lock_guard lock(mutex_);
    open_ = false;
    records_.clear();
    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    if (ec)
        return IdentityError::StorageFailure;

    struct stat metadata {};
    if (::lstat(directory_.c_str(), &metadata) != 0 ||
        !S_ISDIR(metadata.st_mode) || S_ISLNK(metadata.st_mode) ||
        metadata.st_uid != ::geteuid() ||
        ::chmod(directory_.c_str(), S_IRWXU) != 0 ||
        ::lstat(directory_.c_str(), &metadata) != 0 ||
        (metadata.st_mode & 0077) != 0)
        return IdentityError::StorageFailure;

    const int directory_fd = ::open(directory_.c_str(),
        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory_fd < 0)
        return IdentityError::StorageFailure;
    const int scan_fd = ::dup(directory_fd);
    if (scan_fd < 0)
    {
        ::close(directory_fd);
        return IdentityError::StorageFailure;
    }
    DIR* directory = ::fdopendir(scan_fd);
    if (directory == nullptr)
    {
        ::close(scan_fd);
        ::close(directory_fd);
        return IdentityError::StorageFailure;
    }

    bool ok = true;
    while (const auto* entry = ::readdir(directory))
    {
        const std::string filename(entry->d_name);
        if (filename == "." || filename == ".." ||
            filename.size() != 68 || filename.substr(64) != ".otd")
            continue;
        auto record = ReadRecord(filename);
        if (!record.Ok() || FileName(record.value.credential_id) != filename)
        {
            ok = false;
            break;
        }
        for (const auto& [existing_id, existing] : records_)
        {
            static_cast<void>(existing_id);
            if (existing.public_key == record.value.public_key)
            {
                ok = false;
                break;
            }
        }
        if (!ok || !records_.emplace(record.value.credential_id,
                std::move(record.value)).second)
        {
            ok = false;
            break;
        }
    }
    ::closedir(directory);
    ::close(directory_fd);
    if (!ok)
    {
        records_.clear();
        return IdentityError::StorageFailure;
    }
    open_ = true;
    return IdentityError::Ok;
}

Result<OwnerTrustedDeviceRecord> OwnerTrustedDeviceStore::ReadRecord(
    const std::string& filename) const
{
    Result<OwnerTrustedDeviceRecord> result;
    const int directory_fd = ::open(directory_.c_str(),
        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory_fd < 0)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    const int fd = ::openat(directory_fd, filename.c_str(),
        O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    ::close(directory_fd);
    if (fd < 0)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    struct stat metadata {};
    const bool metadata_ok = ::fstat(fd, &metadata) == 0 &&
        S_ISREG(metadata.st_mode) && metadata.st_uid == ::geteuid() &&
        (metadata.st_mode & 0077) == 0 && metadata.st_size > 0 &&
        metadata.st_size <= static_cast<off_t>(kMaximumRecordBytes);
    std::vector<std::uint8_t> bytes;
    const bool read_ok = metadata_ok &&
        ReadAll(fd, bytes, static_cast<std::size_t>(metadata.st_size));
    ::close(fd);
    if (!read_ok || !Deserialize(bytes, result.value) ||
        !ValidCredentialId(result.value.credential_id))
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    return result;
}

Result<void> OwnerTrustedDeviceStore::Store(
    const OwnerTrustedDeviceRecord& record)
{
    std::lock_guard lock(mutex_);
    Result<void> result;
    if (!open_)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    if (!ValidCredentialId(record.credential_id) ||
        sovereign::IsNil(record.owner_principal_id) ||
        record.created_unix_seconds == 0 || !NonZeroKey(record.public_key))
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    if (records_.contains(record.credential_id) ||
        std::any_of(records_.begin(), records_.end(), [&](const auto& entry) {
            return entry.second.public_key == record.public_key;
        }))
    {
        result.error = IdentityError::AlreadyExists;
        return result;
    }

    const int directory_fd = ::open(directory_.c_str(),
        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory_fd < 0)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }

    std::array<std::uint8_t, 12> random{};
    if (!common::FillSecureRandomBytes(random))
    {
        ::close(directory_fd);
        result.error = IdentityError::EntropyUnavailable;
        return result;
    }
    static constexpr char digits[] = "0123456789abcdef";
    std::string temporary = ".trusted-device-";
    for (const auto byte : random)
    {
        temporary.push_back(digits[byte >> 4U]);
        temporary.push_back(digits[byte & 0x0fU]);
    }
    temporary += ".tmp";
    const auto destination = FileName(record.credential_id);
    const auto bytes = Serialize(record);
    const int fd = ::openat(directory_fd, temporary.c_str(),
        O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
        S_IRUSR | S_IWUSR);
    bool written = fd >= 0;
    if (written)
        written = WriteAll(fd, bytes.data(), bytes.size()) && ::fsync(fd) == 0;
    if (fd >= 0 && ::close(fd) != 0)
        written = false;
    bool linked = false;
    if (written)
    {
        linked = ::linkat(directory_fd, temporary.c_str(),
            directory_fd, destination.c_str(), 0) == 0;
        written = linked && ::unlinkat(directory_fd, temporary.c_str(), 0) == 0;
    }
    if (written && ::fsync(directory_fd) != 0)
        written = false;
    if (!written)
    {
        static_cast<void>(::unlinkat(directory_fd, temporary.c_str(), 0));
        if (linked)
            static_cast<void>(::unlinkat(directory_fd, destination.c_str(), 0));
        static_cast<void>(::fsync(directory_fd));
        result.error = IdentityError::StorageFailure;
    }
    else
        records_.emplace(record.credential_id, record);
    ::close(directory_fd);
    return result;
}

Result<OwnerTrustedDeviceRecord> OwnerTrustedDeviceStore::Load(
    const std::string& credential_id) const
{
    std::lock_guard lock(mutex_);
    Result<OwnerTrustedDeviceRecord> result;
    if (!open_)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    if (!ValidCredentialId(credential_id))
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    const auto it = records_.find(credential_id);
    if (it == records_.end())
    {
        result.error = IdentityError::NotFound;
        return result;
    }
    result.value = it->second;
    return result;
}

Result<std::vector<OwnerTrustedDeviceRecord>> OwnerTrustedDeviceStore::List() const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<OwnerTrustedDeviceRecord>> result;
    if (!open_)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    result.value.reserve(records_.size());
    for (const auto& [credential_id, record] : records_)
    {
        static_cast<void>(credential_id);
        result.value.push_back(record);
    }
    return result;
}

Result<void> OwnerTrustedDeviceStore::Revoke(const std::string& credential_id)
{
    std::lock_guard lock(mutex_);
    Result<void> result;
    if (!open_)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    if (!ValidCredentialId(credential_id))
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    const auto it = records_.find(credential_id);
    if (it == records_.end())
    {
        result.error = IdentityError::NotFound;
        return result;
    }
    const int directory_fd = ::open(directory_.c_str(),
        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory_fd < 0)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    const auto filename = FileName(credential_id);
    const bool removed = ::unlinkat(directory_fd, filename.c_str(), 0) == 0;
    if (removed)
        records_.erase(it);
    if (!removed || ::fsync(directory_fd) != 0)
        result.error = IdentityError::StorageFailure;
    ::close(directory_fd);
    return result;
}

bool OwnerTrustedDeviceStore::Exists(const std::string& credential_id) const
{
    std::lock_guard lock(mutex_);
    return open_ && ValidCredentialId(credential_id) &&
        records_.contains(credential_id);
}

} // namespace sovereign::identity
