#include "provider_signing_key_store.hpp"

#include <array>
#include <cstdlib>
#include <memory>
#include <system_error>
#include <utility>

#include <sys/stat.h>
#include <unistd.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

namespace sovereign::workspace_runtime
{
namespace
{

std::string KeyId(const std::array<std::uint8_t, 32>& public_key)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(public_key.data(), public_key.size(), digest.data(), &digest_size,
            EVP_sha256(), nullptr) != 1 || digest_size != 32)
        return {};
    static constexpr char hex[] = "0123456789abcdef";
    std::string id = "hybrid-";
    for (unsigned int i = 0; i < 8; ++i)
    {
        id.push_back(hex[digest[i] >> 4]);
        id.push_back(hex[digest[i] & 0x0f]);
    }
    return id;
}

} // namespace

std::optional<ProviderSigningKeyMaterial> SystemdCredentialProviderKeyStore::Load(
    const std::filesystem::path& credential_file, std::string& error)
{
    error.clear();
    if (!credential_file.is_absolute())
    {
        error = "provider_key_credential_path_not_absolute";
        return std::nullopt;
    }
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(credential_file, ec);
    if (ec || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
    {
        error = "provider_key_credential_missing_or_not_regular";
        return std::nullopt;
    }
    const auto permissions = status.permissions();
    constexpr auto forbidden_permissions = std::filesystem::perms::group_write |
        std::filesystem::perms::group_exec | std::filesystem::perms::others_all;
    if ((permissions & std::filesystem::perms::owner_read) == std::filesystem::perms::none ||
        (permissions & forbidden_permissions) != std::filesystem::perms::none)
    {
        error = "provider_key_credential_permissions_unsafe";
        return std::nullopt;
    }

    // systemd LoadCredentialEncrypted exposes credentials as root:root 0440
    // with a per-service-user ACL. The ACL mask appears as group-read in
    // st_mode; accept that shape only when the effective daemon identity can
    // actually read it. Never accept group write/execute or any other access.
    struct stat metadata {};
    if (::stat(credential_file.c_str(), &metadata) != 0)
    {
        error = "provider_key_credential_stat_failed";
        return std::nullopt;
    }
    if ((permissions & std::filesystem::perms::group_read) != std::filesystem::perms::none &&
        (metadata.st_uid != 0 || metadata.st_gid != 0))
    {
        error = "provider_key_credential_permissions_unsafe";
        return std::nullopt;
    }
    if (::access(credential_file.c_str(), R_OK) != 0)
    {
        error = "provider_key_credential_not_readable_by_service";
        return std::nullopt;
    }
    const auto size = std::filesystem::file_size(credential_file, ec);
    if (ec || size == 0 || size > 16 * 1024)
    {
        error = "provider_key_credential_size_invalid";
        return std::nullopt;
    }

    BIO* raw_bio = BIO_new_file(credential_file.c_str(), "rb");
    if (raw_bio == nullptr)
    {
        error = "provider_key_credential_open_failed";
        return std::nullopt;
    }
    const std::unique_ptr<BIO, decltype(&BIO_free)> bio(raw_bio, BIO_free);
    EVP_PKEY* raw_key = PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr);
    if (raw_key == nullptr)
    {
        error = "provider_key_credential_pem_invalid";
        return std::nullopt;
    }
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(raw_key, EVP_PKEY_free);
    if (EVP_PKEY_is_a(key.get(), "ED25519") != 1)
    {
        error = "provider_key_credential_algorithm_not_ed25519";
        return std::nullopt;
    }

    ProviderSigningKeyMaterial material;
    std::size_t private_size = material.identity.ed25519_private_key.size();
    std::size_t public_size = material.public_key.ed25519_public_key.size();
    if (EVP_PKEY_get_raw_private_key(key.get(), material.identity.ed25519_private_key.data(),
            &private_size) != 1 ||
        EVP_PKEY_get_raw_public_key(key.get(), material.public_key.ed25519_public_key.data(),
            &public_size) != 1 || private_size != 32 || public_size != 32)
    {
        error = "provider_key_credential_raw_key_extract_failed";
        return std::nullopt;
    }

    material.identity.key_id = KeyId(material.public_key.ed25519_public_key);
    if (material.identity.key_id.empty())
    {
        error = "provider_key_credential_key_id_failed";
        return std::nullopt;
    }
    material.public_key.provider_id = "sovereign.hybrid.workspace-runtime";
    material.public_key.key_id = material.identity.key_id;
    return std::optional<ProviderSigningKeyMaterial>(std::move(material));
}

std::optional<ProviderSigningKeyMaterial> SystemdCredentialProviderKeyStore::LoadFromEnvironment(
    std::string& error)
{
    const char* explicit_credential = std::getenv("SOVEREIGN_PROVIDER_KEY_CREDENTIAL");
    if (explicit_credential != nullptr && explicit_credential[0] != '\0')
        return Load(std::filesystem::path(explicit_credential), error);
    const char* directory = std::getenv("CREDENTIALS_DIRECTORY");
    if (directory == nullptr || directory[0] == '\0')
    {
        error = "systemd_credentials_directory_unavailable";
        return std::nullopt;
    }
    const std::filesystem::path credential_directory(directory);
    if (!credential_directory.is_absolute())
    {
        error = "systemd_credentials_directory_not_absolute";
        return std::nullopt;
    }
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(credential_directory, ec);
    if (ec || std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status))
    {
        error = "systemd_credentials_directory_invalid";
        return std::nullopt;
    }
    return Load(credential_directory / "provider-signing-key", error);
}

} // namespace sovereign::workspace_runtime
