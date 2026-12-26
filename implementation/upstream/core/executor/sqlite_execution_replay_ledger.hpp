#pragma once

#include "orchestration_engine.hpp"

#include <atomic>
#include <mutex>
#include <string>

struct sqlite3;

namespace sovereign::executor
{

// Durable, fail-closed replay ledger for governed cognitive execution sequences.
// A claimed key is never silently re-opened: InProgress after restart requires
// explicit reconciliation rather than automatic re-execution.
class SqliteExecutionReplayLedger final : public cognitive::ExecutionReplayLedger
{
public:
    explicit SqliteExecutionReplayLedger(const std::string& database_path);
    ~SqliteExecutionReplayLedger() override;

    SqliteExecutionReplayLedger(const SqliteExecutionReplayLedger&) = delete;
    SqliteExecutionReplayLedger& operator=(const SqliteExecutionReplayLedger&) = delete;

    [[nodiscard]] bool Ready() const noexcept;
    [[nodiscard]] bool Durable() const noexcept override;
    void Close() noexcept;

    cognitive::ExecutionLedgerError Claim(
        const cognitive::ExecutionLedgerKey& key, std::size_t step_count) override;
    cognitive::ExecutionLedgerError RecordDispatchIntent(
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        const cognitive::ExecutionDispatchIntent& intent) override;
    cognitive::ExecutionLedgerError RecordVerifiedStep(
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        const std::string& evidence_ref,
        const std::string& verification_detail) override;
    cognitive::ExecutionLedgerError Complete(
        const cognitive::ExecutionLedgerKey& key) override;
    cognitive::ExecutionLedgerError Fail(
        const cognitive::ExecutionLedgerKey& key, const std::string& detail) override;
    cognitive::ExecutionLedgerError MarkIndeterminate(
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        const std::string& detail) override;
    cognitive::ExecutionLedgerError ResolveIndeterminate(
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        cognitive::ExecutionIndeterminateResolution resolution,
        const std::string& evidence_ref,
        const std::string& verification_detail) override;
    cognitive::ExecutionLedgerReadResult Read(
        const cognitive::ExecutionLedgerKey& key) const override;

private:
    sqlite3* database_{nullptr};
    mutable std::mutex mutex_;
    std::atomic<bool> ready_{false};
};

} // namespace sovereign::executor
