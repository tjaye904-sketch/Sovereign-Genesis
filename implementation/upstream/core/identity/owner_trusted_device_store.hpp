#pragma once

#include "identity_types.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace sovereign::identity
{

struct OwnerTrustedDeviceRecord
{
    std::string credential_id;
    PrincipalId owner_principal_id{};
    std::array<std::uint8_t, 32> public_key{};
    std::uint64_t created_unix_seconds{0};
};

// The registry persists only the device's Ed25519 public key and a non-secret
// credential ID. Private keys are generated and retained by the paired device.
class OwnerTrustedDeviceStore
{
public:
    explicit OwnerTrustedDeviceStore(std::filesystem::path directory);

    [[nodiscard]] IdentityError Open();
    [[nodiscard]] Result<void> Store(const OwnerTrustedDeviceRecord& record);
    [[nodiscard]] Result<OwnerTrustedDeviceRecord> Load(
        const std::string& credential_id) const;
    [[nodiscard]] Result<std::vector<OwnerTrustedDeviceRecord>> List() const;
    [[nodiscard]] Result<void> Revoke(const std::string& credential_id);
    [[nodiscard]] bool Exists(const std::string& credential_id) const;

private:
    [[nodiscard]] static bool ValidCredentialId(const std::string& value);
    [[nodiscard]] static std::string FileName(const std::string& credential_id);
    [[nodiscard]] Result<OwnerTrustedDeviceRecord> ReadRecord(
        const std::string& filename) const;

    std::filesystem::path directory_;
    mutable std::mutex mutex_;
    std::map<std::string, OwnerTrustedDeviceRecord> records_;
    bool open_{false};
};

} // namespace sovereign::identity
