#include "owner_face_template_store.hpp"
#include "../common/secure_random.hpp"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>

namespace sovereign::identity
{
namespace
{

constexpr std::string_view kMagic = "SOFTPL01";
constexpr std::size_t kNonceBytes = 12;
constexpr std::size_t kTagBytes = 16;
constexpr std::size_t kEmbeddingSize = 128;
constexpr std::size_t kMaximumModelId = 128;
constexpr std::size_t kMaximumFileBytes = 4096;

bool ValidCredentialId(const std::string& value)
{
    if (value.empty() || value.size() > 128)
        return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
    }) && value.find("..") == std::string::npos;
}

bool ValidTemplate(const OwnerFaceTemplate& value)
{
    if (value.model_id.empty() || value.model_id.size() > kMaximumModelId ||
        value.model_id.find('\0') != std::string::npos ||
        value.created_unix_seconds == 0 || value.embedding.size() != kEmbeddingSize)
        return false;
    double norm_squared = 0.0;
    for (const float component : value.embedding)
    {
        if (!std::isfinite(component))
            return false;
        norm_squared += static_cast<double>(component) * component;
    }
    return std::isfinite(norm_squared) && norm_squared > 1.0e-12;
}

void AppendU32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value >> 24));
    out.push_back(static_cast<std::uint8_t>(value >> 16));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}

void AppendU64(std::vector<std::uint8_t>& out, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8)
        out.push_back(static_cast<std::uint8_t>(value >> shift));
}

bool ReadU32(const std::vector<std::uint8_t>& data, std::size_t& offset, std::uint32_t& value)
{
    if (offset > data.size() || data.size() - offset < 4)
        return false;
    value = (static_cast<std::uint32_t>(data[offset]) << 24) |
        (static_cast<std::uint32_t>(data[offset + 1]) << 16) |
        (static_cast<std::uint32_t>(data[offset + 2]) << 8) |
        static_cast<std::uint32_t>(data[offset + 3]);
    offset += 4;
    return true;
}

bool ReadU64(const std::vector<std::uint8_t>& data, std::size_t& offset, std::uint64_t& value)
{
    if (offset > data.size() || data.size() - offset < 8)
        return false;
    value = 0;
    for (int i = 0; i < 8; ++i)
        value = (value << 8) | data[offset++];
    return true;
}

std::vector<std::uint8_t> Serialize(const OwnerFaceTemplate& value)
{
    std::vector<std::uint8_t> output;
    output.reserve(4 + 8 + 4 + value.model_id.size() + 4 + kEmbeddingSize * 4);
    AppendU32(output, 1);
    AppendU64(output, value.created_unix_seconds);
    AppendU32(output, static_cast<std::uint32_t>(value.model_id.size()));
    output.insert(output.end(), value.model_id.begin(), value.model_id.end());
    AppendU32(output, static_cast<std::uint32_t>(value.embedding.size()));
    for (const float component : value.embedding)
        AppendU32(output, std::bit_cast<std::uint32_t>(component));
    return output;
}

bool Deserialize(const std::vector<std::uint8_t>& data, OwnerFaceTemplate& value)
{
    std::size_t offset = 0;
    std::uint32_t version = 0;
    std::uint32_t model_size = 0;
    std::uint32_t embedding_size = 0;
    OwnerFaceTemplate parsed;
    if (!ReadU32(data, offset, version) || version != 1 ||
        !ReadU64(data, offset, parsed.created_unix_seconds) ||
        !ReadU32(data, offset, model_size) || model_size == 0 ||
        model_size > kMaximumModelId || offset > data.size() ||
        data.size() - offset < model_size)
        return false;
    parsed.model_id.assign(
        reinterpret_cast<const char*>(data.data() + offset), model_size);
    offset += model_size;
    if (!ReadU32(data, offset, embedding_size) || embedding_size != kEmbeddingSize)
        return false;
    parsed.embedding.reserve(embedding_size);
    for (std::uint32_t i = 0; i < embedding_size; ++i)
    {
        std::uint32_t bits = 0;
        if (!ReadU32(data, offset, bits))
            return false;
        parsed.embedding.push_back(std::bit_cast<float>(bits));
    }
    if (offset != data.size() || !ValidTemplate(parsed))
        return false;
    value = std::move(parsed);
    return true;
}

bool DigestHex(const std::string& input, std::string& output)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(input.data(), input.size(), digest.data(), &digest_size,
            EVP_sha256(), nullptr) != 1 || digest_size != 32)
        return false;
    static constexpr char hex[] = "0123456789abcdef";
    output.clear();
    output.reserve(64);
    for (unsigned int i = 0; i < digest_size; ++i)
    {
        output.push_back(hex[digest[i] >> 4]);
        output.push_back(hex[digest[i] & 0x0f]);
    }
    return true;
}

std::vector<std::uint8_t> AssociatedData(const std::string& credential_id)
{
    std::vector<std::uint8_t> aad(kMagic.begin(), kMagic.end());
    aad.insert(aad.end(), credential_id.begin(), credential_id.end());
    return aad;
}

bool Encrypt(
    const std::array<std::uint8_t, 32>& key,
    const std::string& credential_id,
    const std::vector<std::uint8_t>& plaintext,
    std::vector<std::uint8_t>& output)
{
    std::array<std::uint8_t, kNonceBytes> nonce{};
    if (!common::FillSecureRandomBytes(nonce))
        return false;
    const auto aad = AssociatedData(credential_id);
    EVP_CIPHER_CTX* context = EVP_CIPHER_CTX_new();
    if (context == nullptr)
        return false;
    std::vector<std::uint8_t> ciphertext(plaintext.size() + 16);
    int length = 0;
    int total = 0;
    std::array<std::uint8_t, kTagBytes> tag{};
    const bool ok =
        EVP_EncryptInit_ex(context, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
        EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_SET_IVLEN,
            static_cast<int>(nonce.size()), nullptr) == 1 &&
        EVP_EncryptInit_ex(context, nullptr, nullptr, key.data(), nonce.data()) == 1 &&
        EVP_EncryptUpdate(context, nullptr, &length, aad.data(),
            static_cast<int>(aad.size())) == 1 &&
        EVP_EncryptUpdate(context, ciphertext.data(), &length, plaintext.data(),
            static_cast<int>(plaintext.size())) == 1;
    if (ok)
        total = length;
    const bool finalized = ok &&
        EVP_EncryptFinal_ex(context, ciphertext.data() + total, &length) == 1;
    if (finalized)
        total += length;
    const bool tagged = finalized &&
        EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_GET_TAG,
            static_cast<int>(tag.size()), tag.data()) == 1;
    EVP_CIPHER_CTX_free(context);
    if (!tagged)
    {
        OPENSSL_cleanse(ciphertext.data(), ciphertext.size());
        return false;
    }
    ciphertext.resize(static_cast<std::size_t>(total));
    output.clear();
    output.insert(output.end(), kMagic.begin(), kMagic.end());
    output.insert(output.end(), nonce.begin(), nonce.end());
    output.insert(output.end(), tag.begin(), tag.end());
    AppendU32(output, static_cast<std::uint32_t>(ciphertext.size()));
    output.insert(output.end(), ciphertext.begin(), ciphertext.end());
    OPENSSL_cleanse(ciphertext.data(), ciphertext.size());
    return true;
}

bool Decrypt(
    const std::array<std::uint8_t, 32>& key,
    const std::string& credential_id,
    const std::vector<std::uint8_t>& input,
    std::vector<std::uint8_t>& plaintext)
{
    constexpr std::size_t header_size = kMagic.size() + kNonceBytes + kTagBytes + 4;
    if (input.size() < header_size ||
        !std::equal(kMagic.begin(), kMagic.end(), input.begin()))
        return false;
    std::size_t offset = kMagic.size();
    std::array<std::uint8_t, kNonceBytes> nonce{};
    std::copy_n(input.begin() + static_cast<std::ptrdiff_t>(offset), nonce.size(), nonce.begin());
    offset += nonce.size();
    std::array<std::uint8_t, kTagBytes> tag{};
    std::copy_n(input.begin() + static_cast<std::ptrdiff_t>(offset), tag.size(), tag.begin());
    offset += tag.size();
    std::uint32_t ciphertext_size = 0;
     if (!ReadU32(input, offset, ciphertext_size) ||
        ciphertext_size == 0 || input.size() - offset != ciphertext_size)
        return false;
    const auto aad = AssociatedData(credential_id);
    EVP_CIPHER_CTX* context = EVP_CIPHER_CTX_new();
    if (context == nullptr)
        return false;
    plaintext.assign(ciphertext_size + 16, 0);
    int length = 0;
    int total = 0;
    const bool ok =
        EVP_DecryptInit_ex(context, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
        EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_SET_IVLEN,
            static_cast<int>(nonce.size()), nullptr) == 1 &&
        EVP_DecryptInit_ex(context, nullptr, nullptr, key.data(), nonce.data()) == 1 &&
        EVP_DecryptUpdate(context, nullptr, &length, aad.data(),
            static_cast<int>(aad.size())) == 1 &&
        EVP_DecryptUpdate(context, plaintext.data(), &length,
            input.data() + offset, static_cast<int>(ciphertext_size)) == 1;
    if (ok)
        total = length;
    const bool tag_set = ok &&
        EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_SET_TAG,
            static_cast<int>(tag.size()), tag.data()) == 1;
    const bool finalized = tag_set &&
        EVP_DecryptFinal_ex(context, plaintext.data() + total, &length) == 1;
    if (finalized)
        total += length;
    EVP_CIPHER_CTX_free(context);
    if (!finalized)
    {
        OPENSSL_cleanse(plaintext.data(), plaintext.size());
        plaintext.clear();
        return false;
    }
    plaintext.resize(static_cast<std::size_t>(total));
    return true;
}

bool WriteAll(int fd, const std::uint8_t* data, std::size_t size)
{
    std::size_t offset = 0;
    while (offset < size)
    {
        const ssize_t written = write(fd, data + offset, size - offset);
        if (written < 0)
        {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (written == 0)
            return false;
        offset += static_cast<std::size_t>(written);
    }
    return true;
}

bool ReadAll(int fd, std::vector<std::uint8_t>& data, std::size_t size)
{
    data.assign(size, 0);
    std::size_t offset = 0;
    while (offset < size)
    {
        const ssize_t count = read(fd, data.data() + offset, size - offset);
        if (count < 0)
        {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (count == 0)
            return false;
        offset += static_cast<std::size_t>(count);
    }
    return true;
}

} // namespace

SystemdCredentialFaceTemplateKeyProvider::SystemdCredentialFaceTemplateKeyProvider(
    std::filesystem::path path)
    : path_(std::move(path))
{
}

bool SystemdCredentialFaceTemplateKeyProvider::ReadKey(
    std::array<std::uint8_t, 32>& key) const
{
    key.fill(0);
    const int fd = open(path_.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return false;
    struct stat metadata {};
    const bool metadata_ok = fstat(fd, &metadata) == 0 &&
        S_ISREG(metadata.st_mode) && metadata.st_size == 32 &&
        (metadata.st_mode & 0077) == 0 && (metadata.st_mode & S_IRUSR) != 0;
    std::size_t offset = 0;
    bool read_ok = metadata_ok;
    while (read_ok && offset < key.size())
    {
        const ssize_t count = read(fd, key.data() + offset, key.size() - offset);
        if (count < 0)
        {
            if (errno == EINTR)
                continue;
            read_ok = false;
            break;
        }
        if (count == 0)
        {
            read_ok = false;
            break;
        }
        offset += static_cast<std::size_t>(count);
    }
    close(fd);
    if (!read_ok || offset != key.size())
    {
        OPENSSL_cleanse(key.data(), key.size());
        key.fill(0);
        return false;
    }
    return true;
}

OwnerFaceTemplateStore::OwnerFaceTemplateStore(
    std::filesystem::path directory,
    const FaceTemplateKeyProvider& key_provider)
    : directory_(std::move(directory))
    , key_provider_(key_provider)
{
}

IdentityError OwnerFaceTemplateStore::Open()
{
    std::lock_guard lock(mutex_);
    open_ = false;
    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    if (ec)
        return IdentityError::StorageFailure;
    struct stat metadata {};
    if (lstat(directory_.c_str(), &metadata) != 0 || !S_ISDIR(metadata.st_mode) ||
        S_ISLNK(metadata.st_mode) || metadata.st_uid != geteuid())
        return IdentityError::StorageFailure;
    if (chmod(directory_.c_str(), S_IRWXU) != 0 ||
        lstat(directory_.c_str(), &metadata) != 0 ||
        (metadata.st_mode & 0077) != 0)
        return IdentityError::StorageFailure;
    open_ = true;
    return IdentityError::Ok;
}

std::string OwnerFaceTemplateStore::FileName(const std::string& credential_id) const
{
    std::string digest;
    return DigestHex(credential_id, digest) ? digest + ".oft" : std::string{};
}

Result<void> OwnerFaceTemplateStore::Store(
    const std::string& credential_id,
    const OwnerFaceTemplate& face_template)
{
    std::lock_guard lock(mutex_);
    Result<void> result;
    if (!open_)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    if (!ValidCredentialId(credential_id) || !ValidTemplate(face_template))
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    std::array<std::uint8_t, 32> key{};
    if (!key_provider_.ReadKey(key))
    {
        OPENSSL_cleanse(key.data(), key.size());
        result.error = IdentityError::CryptoFailure;
        return result;
    }
    auto plaintext = Serialize(face_template);
    std::vector<std::uint8_t> encrypted;
    const bool encrypted_ok = Encrypt(key, credential_id, plaintext, encrypted);
    OPENSSL_cleanse(plaintext.data(), plaintext.size());
    OPENSSL_cleanse(key.data(), key.size());
    if (!encrypted_ok || encrypted.size() > kMaximumFileBytes)
    {
        OPENSSL_cleanse(encrypted.data(), encrypted.size());
        result.error = IdentityError::CryptoFailure;
        return result;
    }

    const int directory_fd = open(directory_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory_fd < 0)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    std::array<std::uint8_t, 12> random{};
    if (!common::FillSecureRandomBytes(random))
    {
        close(directory_fd);
        result.error = IdentityError::EntropyUnavailable;
        return result;
    }
    static constexpr char hex[] = "0123456789abcdef";
    std::string temporary = ".face-template-";
    for (const auto byte : random)
    {
        temporary.push_back(hex[byte >> 4]);
        temporary.push_back(hex[byte & 0x0f]);
    }
    temporary += ".tmp";
    const std::string destination = FileName(credential_id);
    const int fd = openat(directory_fd, temporary.c_str(),
        O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
    bool written = fd >= 0;
    if (written)
        written = WriteAll(fd, encrypted.data(), encrypted.size()) && fsync(fd) == 0;
    if (fd >= 0 && close(fd) != 0)
        written = false;
    bool renamed = false;
    if (written)
    {
        renamed = renameat(directory_fd, temporary.c_str(), directory_fd, destination.c_str()) == 0;
        written = renamed;
    }
    if (written && fsync(directory_fd) != 0)
    {
        // Do not leave a newly enrolled template behind when durable commit fails.
        static_cast<void>(unlinkat(directory_fd, destination.c_str(), 0));
        static_cast<void>(fsync(directory_fd));
        written = false;
    }
    if (!written)
    {
        static_cast<void>(unlinkat(directory_fd, temporary.c_str(), 0));
        result.error = IdentityError::StorageFailure;
    }
    close(directory_fd);
    OPENSSL_cleanse(encrypted.data(), encrypted.size());
    return result;
}

Result<OwnerFaceTemplate> OwnerFaceTemplateStore::Load(
    const std::string& credential_id) const
{
    std::lock_guard lock(mutex_);
    Result<OwnerFaceTemplate> result;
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
    const int directory_fd = open(directory_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory_fd < 0)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    const std::string filename = FileName(credential_id);
    const int fd = openat(directory_fd, filename.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    close(directory_fd);
    if (fd < 0)
    {
        result.error = errno == ENOENT ? IdentityError::NotFound : IdentityError::StorageFailure;
        return result;
    }
    struct stat metadata {};
    const bool metadata_ok = fstat(fd, &metadata) == 0 && S_ISREG(metadata.st_mode) &&
        metadata.st_uid == geteuid() && (metadata.st_mode & 0077) == 0 &&
        metadata.st_size > 0 && metadata.st_size <= static_cast<off_t>(kMaximumFileBytes);
    std::vector<std::uint8_t> encrypted;
    const bool read_ok = metadata_ok &&
        ReadAll(fd, encrypted, static_cast<std::size_t>(metadata.st_size));
    close(fd);
    if (!read_ok)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    std::array<std::uint8_t, 32> key{};
    if (!key_provider_.ReadKey(key))
    {
        OPENSSL_cleanse(key.data(), key.size());
        OPENSSL_cleanse(encrypted.data(), encrypted.size());
        result.error = IdentityError::CryptoFailure;
        return result;
    }
    std::vector<std::uint8_t> plaintext;
    const bool decrypted = Decrypt(key, credential_id, encrypted, plaintext);
    OPENSSL_cleanse(key.data(), key.size());
    OPENSSL_cleanse(encrypted.data(), encrypted.size());
    if (!decrypted || !Deserialize(plaintext, result.value))
    {
        OPENSSL_cleanse(plaintext.data(), plaintext.size());
        result.error = IdentityError::CryptoFailure;
        return result;
    }
    OPENSSL_cleanse(plaintext.data(), plaintext.size());
    return result;
}

Result<void> OwnerFaceTemplateStore::Revoke(const std::string& credential_id)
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
    const int directory_fd = open(directory_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory_fd < 0)
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    const std::string filename = FileName(credential_id);
    if (unlinkat(directory_fd, filename.c_str(), 0) != 0 && errno != ENOENT)
        result.error = IdentityError::StorageFailure;
    else if (fsync(directory_fd) != 0)
        result.error = IdentityError::StorageFailure;
    close(directory_fd);
    return result;
}

bool OwnerFaceTemplateStore::Exists(const std::string& credential_id) const
{
    std::lock_guard lock(mutex_);
    if (!open_ || !ValidCredentialId(credential_id))
        return false;
    const int directory_fd = open(directory_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory_fd < 0)
        return false;
    const std::string filename = FileName(credential_id);
    struct stat metadata {};
    const bool exists = fstatat(directory_fd, filename.c_str(), &metadata, AT_SYMLINK_NOFOLLOW) == 0 &&
        S_ISREG(metadata.st_mode) && metadata.st_uid == geteuid() &&
        (metadata.st_mode & 0077) == 0;
    close(directory_fd);
    return exists;
}

} // namespace sovereign::identity
