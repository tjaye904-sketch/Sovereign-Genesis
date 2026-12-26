#pragma once

#include "workspace_runtime_provider.hpp"

#include <mutex>
#include <string>

struct sqlite3;

namespace sovereign::workspace_runtime
{

// Core-owned durable trust registry. Public keys are pinned by an owner-controlled
// bootstrap workflow; this class never creates trust from provider-supplied metadata.
class SqliteProviderTrustStore final : public ProviderTrustRegistry
{
public:
    explicit SqliteProviderTrustStore(const std::string& database_path);
    ~SqliteProviderTrustStore() override;

    SqliteProviderTrustStore(const SqliteProviderTrustStore&) = delete;
    SqliteProviderTrustStore& operator=(const SqliteProviderTrustStore&) = delete;

    [[nodiscard]] bool Ready() const noexcept;
    [[nodiscard]] bool TrustKey(const ProviderPublicKey& key) override;
    [[nodiscard]] bool RotateKey(
        const std::string& provider_id,
        const std::string& old_key_id,
        const ProviderPublicKey& replacement,
        std::uint64_t rotated_at_unix) override;
    [[nodiscard]] bool RevokeKey(
        const std::string& provider_id,
        const std::string& key_id,
        std::uint64_t revoked_at_unix) override;
    [[nodiscard]] bool PinDescriptor(
        const ProviderDescriptor& descriptor,
        std::uint64_t pinned_at_unix) override;
    [[nodiscard]] bool ReplaceDescriptor(
        const std::string& provider_id,
        const std::string& expected_current_digest,
        const ProviderDescriptor& replacement,
        std::uint64_t replaced_at_unix) override;
    [[nodiscard]] bool RevokeDescriptor(
        const std::string& provider_id,
        const std::string& expected_current_digest,
        std::uint64_t revoked_at_unix) override;
    [[nodiscard]] bool ResolveDescriptor(
        const std::string& provider_id,
        ProviderDescriptor& descriptor,
        std::string& descriptor_digest) const override;
    [[nodiscard]] bool RegisterSession(const ProviderSession& session) override;
    [[nodiscard]] bool ResolveSession(
        const std::string& session_id,
        ProviderSessionRecord& session_record) const override;
    [[nodiscard]] bool RevokeSession(
        const std::string& provider_id,
        const std::string& session_id,
        std::uint64_t revoked_at_unix) override;

    [[nodiscard]] bool Resolve(
        const std::string& provider_id,
        const std::string& key_id,
        ProviderPublicKey& result) const override;
    [[nodiscard]] bool Durable() const noexcept override;

private:
    sqlite3* database_{nullptr};
    mutable std::mutex mutex_;
    bool ready_{false};
};

// The receipt ledger commits replay keys and provider sequence advancement in one
// SQLite transaction (BEGIN IMMEDIATE + synchronous=FULL). A failed commit fails closed.
class SqliteProviderReceiptReplayGuard final : public ProviderReceiptReplayGuard
{
public:
    explicit SqliteProviderReceiptReplayGuard(const std::string& database_path);
    ~SqliteProviderReceiptReplayGuard() override;

    SqliteProviderReceiptReplayGuard(const SqliteProviderReceiptReplayGuard&) = delete;
    SqliteProviderReceiptReplayGuard& operator=(const SqliteProviderReceiptReplayGuard&) = delete;

    [[nodiscard]] bool Ready() const noexcept;
    RuntimeProviderError Accept(const ProviderReceipt& receipt) override;
    [[nodiscard]] bool Durable() const noexcept override;

private:
    sqlite3* database_{nullptr};
    mutable std::mutex mutex_;
    bool ready_{false};
};

} // namespace sovereign::workspace_runtime
