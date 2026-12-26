#pragma once

#include "hybrid_runtime_supervisor.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace sovereign::workspace_runtime
{

struct ProviderSigningKeyMaterial
{
    ProviderSigningIdentity identity;
    ProviderPublicKey public_key;
    ProviderSigningKeyMaterial() = default;
    ProviderSigningKeyMaterial(const ProviderSigningKeyMaterial&) = delete;
    ProviderSigningKeyMaterial& operator=(const ProviderSigningKeyMaterial&) = delete;
    ProviderSigningKeyMaterial(ProviderSigningKeyMaterial&&) noexcept = default;
    ProviderSigningKeyMaterial& operator=(ProviderSigningKeyMaterial&&) noexcept = default;
};

// Loads a PEM Ed25519 private key from a systemd-provided transient credential.
// It never decrypts TPM blobs itself and never writes plaintext key material.
class SystemdCredentialProviderKeyStore
{
public:
    [[nodiscard]] static std::optional<ProviderSigningKeyMaterial> Load(
        const std::filesystem::path& credential_file, std::string& error);
    [[nodiscard]] static std::optional<ProviderSigningKeyMaterial> LoadFromEnvironment(
        std::string& error);
};

} // namespace sovereign::workspace_runtime
