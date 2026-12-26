#pragma once

#include "audit_types.hpp"
#include "secure_random.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace sovereign::audit
{

// Append-only local audit log (product DoD for identity/governance events).
// Does not carry secrets. File-backed under data_root/audit.
class AuditLog
{
public:
    using Observer = std::function<void(AuditOperation, AuditError)>;

    explicit AuditLog(common::SecureRandomBytesProvider random_bytes_provider = nullptr);
    void SetObserver(Observer observer);
    AuditError Open(const std::filesystem::path& directory);
    void Close() noexcept;

    Result<AuditEntryId> Append(const AuditEntry& entry);
    Result<std::vector<AuditEntry>> List(std::size_t limit = 100) const;
    // Phase XII: integrity of append-only log
    Result<bool> VerifyChain() const;
    Result<std::string> ChainTip() const;

    Result<std::vector<AuditEntry>> ListByCategory(
        const std::string& category,
        std::size_t limit = 100) const;

private:
    AuditError Load();
    AuditError AppendLine(const AuditEntry& entry) const;
    [[nodiscard]] bool VerifyChainUnlocked() const;
    Result<AuditEntryId> NewId() const;
    static std::uint64_t Now();
    static void NotifyObserver(
        const std::shared_ptr<const Observer>& observer,
        AuditOperation operation,
        AuditError error) noexcept;

    mutable std::mutex mutex_;
    std::shared_ptr<const Observer> observer_;
    bool open_{false};
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
    std::filesystem::path directory_;
    std::vector<AuditEntry> entries_;
};

} // namespace sovereign::audit
