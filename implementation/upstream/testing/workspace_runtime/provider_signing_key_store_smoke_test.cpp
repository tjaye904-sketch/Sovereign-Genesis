#include "provider_signing_key_store.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <string>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

using namespace sovereign::workspace_runtime;

int main()
{
    const auto root = std::filesystem::temp_directory_path() / "sovereign-provider-key-store-test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "credentials", ec);
    assert(!ec);

    EVP_PKEY_CTX* key_context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    assert(key_context != nullptr);
    EVP_PKEY* key = nullptr;
    assert(EVP_PKEY_keygen_init(key_context) == 1 && EVP_PKEY_keygen(key_context, &key) == 1);
    EVP_PKEY_CTX_free(key_context);

    std::array<std::uint8_t, 32> expected_private{};
    std::array<std::uint8_t, 32> expected_public{};
    std::size_t private_size = expected_private.size();
    std::size_t public_size = expected_public.size();
    assert(EVP_PKEY_get_raw_private_key(key, expected_private.data(), &private_size) == 1);
    assert(EVP_PKEY_get_raw_public_key(key, expected_public.data(), &public_size) == 1);
    assert(private_size == 32 && public_size == 32);

    const auto credential_file = root / "credentials" / "provider-signing-key";
    BIO* output = BIO_new_file(credential_file.c_str(), "wb");
    assert(output != nullptr);
    assert(PEM_write_bio_PrivateKey(output, key, nullptr, nullptr, 0, nullptr, nullptr) == 1);
    BIO_free(output);
    EVP_PKEY_free(key);
    std::filesystem::permissions(credential_file, std::filesystem::perms::owner_read,
        std::filesystem::perm_options::replace, ec);
    assert(!ec);
    std::filesystem::permissions(root / "credentials", std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace, ec);
    assert(!ec);

    assert(::setenv("CREDENTIALS_DIRECTORY", (root / "credentials").c_str(), 1) == 0);
    std::string error;
    auto loaded = SystemdCredentialProviderKeyStore::LoadFromEnvironment(error);
    assert(loaded.has_value() && error.empty());
    assert(loaded->public_key.provider_id == "sovereign.hybrid.workspace-runtime");
    assert(loaded->public_key.key_id.rfind("hybrid-", 0) == 0);
    assert(loaded->identity.key_id == loaded->public_key.key_id);
    assert(loaded->identity.ed25519_private_key == expected_private);
    assert(loaded->public_key.ed25519_public_key == expected_public);
    assert(!SystemdCredentialProviderKeyStore::Load("relative-provider-key.pem", error).has_value());
    assert(error == "provider_key_credential_path_not_absolute");

    auto moved_identity = std::move(loaded->identity);
    assert(std::all_of(loaded->identity.ed25519_private_key.begin(),
        loaded->identity.ed25519_private_key.end(), [](std::uint8_t byte) { return byte == 0; }));
    assert(moved_identity.ed25519_private_key == expected_private);

    std::filesystem::permissions(credential_file,
        std::filesystem::perms::owner_read | std::filesystem::perms::group_read,
        std::filesystem::perm_options::replace, ec);
    assert(!ec);
    // Group-readable credentials are reserved for systemd's root:root
    // per-service ACL delivery; an ordinary user-owned file is not accepted.
    assert(!SystemdCredentialProviderKeyStore::Load(credential_file, error).has_value());
    assert(error == "provider_key_credential_permissions_unsafe");

    std::filesystem::permissions(credential_file,
        std::filesystem::perms::owner_read | std::filesystem::perms::group_write,
        std::filesystem::perm_options::replace, ec);
    assert(!ec);
    assert(!SystemdCredentialProviderKeyStore::Load(credential_file, error).has_value());
    assert(error == "provider_key_credential_permissions_unsafe");

    std::filesystem::permissions(credential_file,
        std::filesystem::perms::owner_read, std::filesystem::perm_options::replace, ec);
    assert(!ec);

    const auto symlink = root / "credentials-link";
    std::filesystem::create_directory_symlink(root / "credentials", symlink, ec);
    assert(!ec);
    assert(::setenv("CREDENTIALS_DIRECTORY", symlink.c_str(), 1) == 0);
    assert(!SystemdCredentialProviderKeyStore::LoadFromEnvironment(error).has_value());
    assert(error == "systemd_credentials_directory_invalid");

    OPENSSL_cleanse(expected_private.data(), expected_private.size());
    OPENSSL_cleanse(moved_identity.ed25519_private_key.data(), moved_identity.ed25519_private_key.size());
    std::filesystem::remove_all(root, ec);
    return 0;
}
