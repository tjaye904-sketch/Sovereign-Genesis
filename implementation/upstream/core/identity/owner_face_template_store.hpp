#pragma once

#include "identity_types.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace sovereign::identity
{

struct OwnerFaceTemplate
{
    std::string model_id;
    std::uint64_t created_unix_seconds{0};
    std::vector<float> embedding;
};

class FaceTemplateKeyProvider
{
public:
    virtual ~FaceTemplateKeyProvider() = default;
    // Returns a transient 256-bit key. Implementations must never log or persist it.
    [[nodiscard]] virtual bool ReadKey(std::array<std::uint8_t, 32>& key) const = 0;
};

// Reads a 32-byte key from a systemd LoadCredentialEncrypted runtime credential.
// The encrypted source credential should be TPM2-protected at rest.
class SystemdCredentialFaceTemplateKeyProvider final : public FaceTemplateKeyProvider
{
public:
    explicit SystemdCredentialFaceTemplateKeyProvider(std::filesystem::path path);
    [[nodiscard]] bool ReadKey(std::array<std::uint8_t, 32>& key) const override;

private:
    std::filesystem::path path_;
};

// Stores only AES-256-GCM ciphertext. Raw embeddings exist only in caller memory.
// Files are owner-only, atomically replaced, authenticated against the credential ID,
// and never included in ordinary audit or telemetry.
class OwnerFaceTemplateStore
{
public:
    OwnerFaceTemplateStore(
        std::filesystem::path directory,
        const FaceTemplateKeyProvider& key_provider);

    [[nodiscard]] IdentityError Open();
    [[nodiscard]] Result<void> Store(
        const std::string& credential_id,
        const OwnerFaceTemplate& face_template);
    [[nodiscard]] Result<OwnerFaceTemplate> Load(
        const std::string& credential_id) const;
    [[nodiscard]] Result<void> Revoke(const std::string& credential_id);
    [[nodiscard]] bool Exists(const std::string& credential_id) const;

private:
    [[nodiscard]] std::string FileName(const std::string& credential_id) const;

    std::filesystem::path directory_;
    const FaceTemplateKeyProvider& key_provider_;
    mutable std::mutex mutex_;
    bool open_{false};
};

} // namespace sovereign::identity
