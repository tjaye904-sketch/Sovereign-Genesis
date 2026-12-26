#include "sqlite_execution_replay_ledger.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string_view>
#include <utility>
#include <sys/stat.h>
#include <unistd.h>

namespace sovereign::executor
{
namespace
{
using cognitive::ExecutionLedgerError;
using cognitive::ExecutionLedgerKey;

constexpr int kSchemaVersion = 2;
constexpr std::size_t kMaxText = 4096;

bool ValidOptionalText(const std::string& value, std::size_t maximum = kMaxText)
{
    return value.size() <= maximum &&
        std::none_of(value.begin(), value.end(), [](unsigned char ch) {
            return ch < 0x20 || ch == 0x7f;
        });
}

bool ValidText(const std::string& value, std::size_t maximum = kMaxText)
{
    return !value.empty() && ValidOptionalText(value, maximum);
}

bool ValidKey(const ExecutionLedgerKey& key)
{
    if (key.plan_sha256.size() != 71 ||
        key.plan_sha256.compare(0, 7, "sha256:") != 0)
        return false;
    return std::all_of(key.plan_sha256.begin() + 7, key.plan_sha256.end(),
        [](unsigned char ch) { return std::isxdigit(ch) != 0; });
}

bool Exec(sqlite3* database, const char* sql)
{
    return sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}


class Transaction
{
public:
    explicit Transaction(sqlite3* database, bool immediate = true)
        : database_(database)
        , active_(database_ != nullptr &&
            Exec(database_, immediate ? "BEGIN IMMEDIATE;" : "BEGIN;"))
    {
    }

    ~Transaction()
    {
        if (active_)
            static_cast<void>(Exec(database_, "ROLLBACK;"));
    }

    [[nodiscard]] bool Active() const noexcept { return active_; }

    [[nodiscard]] bool Commit()
    {
        if (!active_ || !Exec(database_, "COMMIT;"))
            return false;
        active_ = false;
        return true;
    }

private:
    sqlite3* database_{nullptr};
    bool active_{false};
};

bool BindText(sqlite3_stmt* statement, int index, const std::string& value)
{
    return sqlite3_bind_text(
        statement, index, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT) == SQLITE_OK;
}

bool BindKey(sqlite3_stmt* statement, const ExecutionLedgerKey& key)
{
    return BindText(statement, 1, key.plan_sha256) &&
        sqlite3_bind_blob(statement, 2, key.decision_id.data(),
            static_cast<int>(key.decision_id.size()), SQLITE_TRANSIENT) == SQLITE_OK;
}

bool ReadTextColumn(sqlite3_stmt* statement, int column, std::string& value)
{
    const auto* text = sqlite3_column_text(statement, column);
    const int size = sqlite3_column_bytes(statement, column);
    if (text == nullptr || size < 0)
        return false;
    value.assign(reinterpret_cast<const char*>(text), static_cast<std::size_t>(size));
    return true;
}

constexpr std::string_view kDispatchIntentPrefix = "dispatch-intent-v1|";

bool ValidDigestHex(std::string_view value)
{
    return value.size() == 64 &&
        std::all_of(value.begin(), value.end(),
            [](unsigned char ch) { return std::isxdigit(ch) != 0; });
}

bool ValidSha256Reference(std::string_view value)
{
    return value.size() == 71 && value.substr(0, 7) == "sha256:" &&
        ValidDigestHex(value.substr(7));
}

void AppendLengthField(std::string& output, const std::string& value)
{
    output += std::to_string(value.size());
    output.push_back(':');
    output += value;
}

bool ReadLengthField(std::string_view input, std::size_t& offset, std::string& value)
{
    const auto colon = input.find(':', offset);
    if (colon == std::string_view::npos || colon == offset)
        return false;
    std::size_t length = 0;
    for (std::size_t i = offset; i < colon; ++i)
    {
        if (input[i] < '0' || input[i] > '9')
            return false;
        const auto digit = static_cast<std::size_t>(input[i] - '0');
        if (length > (std::numeric_limits<std::size_t>::max() - digit) / 10)
            return false;
        length = length * 10 + digit;
    }
    offset = colon + 1;
    if (length > input.size() - offset)
        return false;
    value.assign(input.substr(offset, length));
    offset += length;
    return true;
}

std::string DispatchIntentDetail(
    const cognitive::ExecutionDispatchIntent& intent,
    cognitive::ExecutionDispatchIntentState state,
    const std::string& outcome_detail = {})
{
    std::string value(kDispatchIntentPrefix);
    value += std::to_string(static_cast<unsigned>(state));
    value.push_back('|');
    AppendLengthField(value, intent.request_id);
    AppendLengthField(value, intent.idempotency_key);
    AppendLengthField(value, intent.adapter_id);
    AppendLengthField(value, intent.descriptor_sha256);
    AppendLengthField(value, intent.payload_sha256);
    AppendLengthField(value, std::to_string(intent.trust_generation));
    if (!outcome_detail.empty())
    {
        value.push_back('|');
        AppendLengthField(value, outcome_detail);
    }
    return value;
}

bool ParseDispatchIntentDetail(
    const std::string& detail,
    cognitive::ExecutionDispatchIntent& intent)
{
    if (detail.compare(0, kDispatchIntentPrefix.size(), kDispatchIntentPrefix) != 0)
        return false;
    const std::string_view input(detail);
    std::size_t offset = kDispatchIntentPrefix.size();
    const auto state_end = input.find('|', offset);
    if (state_end == std::string_view::npos || state_end == offset)
        return false;
    if (state_end - offset != 1 || input[offset] < '0' || input[offset] > '3')
        return false;
    const unsigned state = static_cast<unsigned>(input[offset] - '0');
    if (state > static_cast<unsigned>(
            cognitive::ExecutionDispatchIntentState::ReconciledNotCompleted))
        return false;
    intent.state = static_cast<cognitive::ExecutionDispatchIntentState>(state);
    offset = state_end + 1;
    std::string generation;
    if (!ReadLengthField(input, offset, intent.request_id) ||
        !ReadLengthField(input, offset, intent.idempotency_key) ||
        !ReadLengthField(input, offset, intent.adapter_id) ||
        !ReadLengthField(input, offset, intent.descriptor_sha256) ||
        !ReadLengthField(input, offset, intent.payload_sha256) ||
        !ReadLengthField(input, offset, generation) ||
        !ValidText(intent.request_id, 256) ||
        !ValidText(intent.idempotency_key, 256) ||
        !ValidText(intent.adapter_id, 128) ||
        !ValidDigestHex(intent.descriptor_sha256) ||
        !ValidDigestHex(intent.payload_sha256) ||
        !ValidSha256Reference(intent.idempotency_key) ||
        !ValidText(generation, 24))
        return false;
    if (!std::all_of(generation.begin(), generation.end(),
            [](unsigned char ch) { return std::isdigit(ch) != 0; }))
        return false;
    try
    {
        intent.trust_generation = std::stoull(generation);
    }
    catch (...)
    {
        return false;
    }
    return intent.trust_generation != 0;
}

bool ReadPragmaText(sqlite3* database, const char* sql, std::string& value)
{
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database, sql, -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const int step = sqlite3_step(statement);
    const bool valid = step == SQLITE_ROW &&
        ReadTextColumn(statement, 0, value);
    sqlite3_finalize(statement);
    return valid;
}

bool ReadPragmaInteger(sqlite3* database, const char* sql, int& value)
{
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database, sql, -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const int step = sqlite3_step(statement);
    const bool valid = step == SQLITE_ROW;
    if (valid)
        value = sqlite3_column_int(statement, 0);
    sqlite3_finalize(statement);
    return valid;
}

bool NoSymlinkComponents(const std::filesystem::path& path)
{
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error).lexically_normal();
    if (error)
        return false;
    auto current = absolute.root_path();
    for (const auto& component : absolute.relative_path())
    {
        if (component.empty())
            continue;
        current /= component;
        struct stat metadata {};
        if (lstat(current.c_str(), &metadata) != 0 || S_ISLNK(metadata.st_mode))
            return false;
    }
    return true;
}

bool ConfigureDatabase(sqlite3* database)
{
    if (sqlite3_busy_timeout(database, 5000) != SQLITE_OK ||
        !Exec(database,
            "PRAGMA journal_mode=WAL;"
            "PRAGMA synchronous=FULL;"
            "PRAGMA foreign_keys=ON;"
            "PRAGMA trusted_schema=OFF;"
            "PRAGMA wal_autocheckpoint=1000;"))
        return false;

    int defensive = 0;
    if (sqlite3_db_config(database, SQLITE_DBCONFIG_DEFENSIVE, 1, &defensive) != SQLITE_OK ||
        defensive != 1)
        return false;

    std::string journal_mode;
    int synchronous = 0;
    int foreign_keys = 0;
    int trusted_schema = 1;
    if (!ReadPragmaText(database, "PRAGMA journal_mode;", journal_mode) ||
        journal_mode != "wal" ||
        !ReadPragmaInteger(database, "PRAGMA synchronous;", synchronous) ||
        synchronous != 2 ||
        !ReadPragmaInteger(database, "PRAGMA foreign_keys;", foreign_keys) ||
        foreign_keys != 1 ||
        !ReadPragmaInteger(database, "PRAGMA trusted_schema;", trusted_schema) ||
        trusted_schema != 0)
        return false;

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database, "PRAGMA quick_check(1);", -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool row = sqlite3_step(statement) == SQLITE_ROW;
    const auto* check = row ? sqlite3_column_text(statement, 0) : nullptr;
    const bool healthy = check != nullptr &&
        std::string_view(reinterpret_cast<const char*>(check)) == "ok";
    sqlite3_finalize(statement);
    if (!healthy)
        return false;

    if (sqlite3_prepare_v2(database, "PRAGMA user_version;", -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool version_row = sqlite3_step(statement) == SQLITE_ROW;
    const int version = version_row ? sqlite3_column_int(statement, 0) : -1;
    sqlite3_finalize(statement);
    if (!version_row || version < 0 || version > kSchemaVersion)
        return false;

    if (version == 0)
    {
        Transaction transaction(database);
        if (!transaction.Active() || !Exec(database,
            "CREATE TABLE execution_sequences ("
            " plan_sha256 TEXT NOT NULL,"
            " decision_id BLOB NOT NULL CHECK(length(decision_id)=16),"
            " state INTEGER NOT NULL CHECK(state IN(0,1,2)),"
            " step_count INTEGER NOT NULL CHECK(step_count>0),"
            " next_step_index INTEGER NOT NULL CHECK(next_step_index>=0 AND next_step_index<=step_count),"
            " failure_detail TEXT NOT NULL DEFAULT '',"
            " created_at_unix INTEGER NOT NULL,"
            " updated_at_unix INTEGER NOT NULL,"
            " PRIMARY KEY(plan_sha256, decision_id));"
            "CREATE TABLE execution_step_receipts ("
            " plan_sha256 TEXT NOT NULL,"
            " decision_id BLOB NOT NULL CHECK(length(decision_id)=16),"
            " step_index INTEGER NOT NULL CHECK(step_index>=0),"
            " evidence_ref TEXT NOT NULL,"
            " verification_detail TEXT NOT NULL,"
            " created_at_unix INTEGER NOT NULL,"
            " PRIMARY KEY(plan_sha256, decision_id, step_index),"
            " FOREIGN KEY(plan_sha256, decision_id)"
            " REFERENCES execution_sequences(plan_sha256, decision_id));"
            "CREATE TABLE execution_indeterminate_records ("
            " plan_sha256 TEXT NOT NULL,"
            " decision_id BLOB NOT NULL CHECK(length(decision_id)=16),"
            " step_index INTEGER NOT NULL CHECK(step_index>=0),"
            " detail TEXT NOT NULL,"
            " resolution INTEGER NOT NULL DEFAULT 0 CHECK(resolution IN(0,1,2)),"
            " reconciliation_evidence_ref TEXT NOT NULL DEFAULT '',"
            " reconciliation_detail TEXT NOT NULL DEFAULT '',"
            " resolved_at_unix INTEGER NOT NULL DEFAULT 0,"
            " created_at_unix INTEGER NOT NULL,"
            " PRIMARY KEY(plan_sha256, decision_id),"
            " FOREIGN KEY(plan_sha256, decision_id)"
            " REFERENCES execution_sequences(plan_sha256, decision_id));"
            "PRAGMA user_version=2;") || !transaction.Commit())
            return false;
    }
    else if (version == 1)
    {
        Transaction transaction(database);
        if (!transaction.Active() || !Exec(database,
            "CREATE TABLE execution_indeterminate_records ("
            " plan_sha256 TEXT NOT NULL,"
            " decision_id BLOB NOT NULL CHECK(length(decision_id)=16),"
            " step_index INTEGER NOT NULL CHECK(step_index>=0),"
            " detail TEXT NOT NULL,"
            " resolution INTEGER NOT NULL DEFAULT 0 CHECK(resolution IN(0,1,2)),"
            " reconciliation_evidence_ref TEXT NOT NULL DEFAULT '',"
            " reconciliation_detail TEXT NOT NULL DEFAULT '',"
            " resolved_at_unix INTEGER NOT NULL DEFAULT 0,"
            " created_at_unix INTEGER NOT NULL,"
            " PRIMARY KEY(plan_sha256, decision_id),"
            " FOREIGN KEY(plan_sha256, decision_id)"
            " REFERENCES execution_sequences(plan_sha256, decision_id));"
            "PRAGMA user_version=2;") || !transaction.Commit())
            return false;
    }
    return true;
}

sqlite3* OpenDatabase(const std::string& path)
{
    if (!ValidText(path, 4096))
        return nullptr;

    std::error_code filesystem_error;
    const std::filesystem::path database_path(path);
    const auto parent = database_path.parent_path().empty()
        ? std::filesystem::current_path(filesystem_error)
        : database_path.parent_path();
    if (filesystem_error)
        return nullptr;

    if (!std::filesystem::is_directory(parent, filesystem_error) || filesystem_error)
        return nullptr;

    struct stat parent_metadata {};
    if (!NoSymlinkComponents(parent) ||
        lstat(parent.c_str(), &parent_metadata) != 0 ||
        !S_ISDIR(parent_metadata.st_mode) ||
        S_ISLNK(parent_metadata.st_mode) ||
        parent_metadata.st_uid != geteuid() ||
        (parent_metadata.st_mode & 0077) != 0)
        return nullptr;

    struct stat before {};
    errno = 0;
    const int before_result = lstat(path.c_str(), &before);
    if (before_result == 0 &&
        (!S_ISREG(before.st_mode) || S_ISLNK(before.st_mode) ||
         before.st_uid != geteuid() || (before.st_mode & 0077) != 0))
        return nullptr;
    if (before_result != 0 && errno != ENOENT)
        return nullptr;

    sqlite3* database = nullptr;
    int open_flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
#ifdef SQLITE_OPEN_NOFOLLOW
    open_flags |= SQLITE_OPEN_NOFOLLOW;
#endif
    if (sqlite3_open_v2(path.c_str(), &database, open_flags, nullptr) != SQLITE_OK)
    {
        if (database != nullptr)
            sqlite3_close(database);
        return nullptr;
    }

    if (chmod(path.c_str(), S_IRUSR | S_IWUSR) != 0)
    {
        sqlite3_close(database);
        return nullptr;
    }

    struct stat after {};
    if (lstat(path.c_str(), &after) != 0 ||
        !S_ISREG(after.st_mode) ||
        S_ISLNK(after.st_mode) ||
        after.st_uid != geteuid() ||
        (after.st_mode & 0077) != 0 ||
        (before_result == 0 &&
            (before.st_ino != after.st_ino || before.st_dev != after.st_dev)) ||
        !ConfigureDatabase(database))
    {
        sqlite3_close(database);
        return nullptr;
    }

    return database;
}

std::uint64_t NowUnixSeconds()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

bool ReadSequence(
    sqlite3* database,
    const ExecutionLedgerKey& key,
    cognitive::ExecutionLedgerRecord& record,
    bool& exists)
{
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database,
        "SELECT state, step_count, next_step_index, failure_detail "
        "FROM execution_sequences WHERE plan_sha256=?1 AND decision_id=?2;",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;

    const bool bound = BindKey(statement, key);
    const int step = bound ? sqlite3_step(statement) : SQLITE_ERROR;
    exists = step == SQLITE_ROW;
    bool valid = step == SQLITE_ROW || step == SQLITE_DONE;
    if (exists)
    {
        const int state = sqlite3_column_int(statement, 0);
        const sqlite3_int64 count = sqlite3_column_int64(statement, 1);
        const sqlite3_int64 next = sqlite3_column_int64(statement, 2);
        std::string failure_detail;
        valid = state >= 0 && state <= 2 &&
            count > 0 && next >= 0 && next <= count &&
            ReadTextColumn(statement, 3, failure_detail) &&
            ValidOptionalText(failure_detail);
        if (valid)
        {
            record.state = static_cast<cognitive::ExecutionLedgerState>(state);
            record.step_count = static_cast<std::size_t>(count);
            record.next_step_index = static_cast<std::size_t>(next);
            record.failure_detail = std::move(failure_detail);
        }
    }
    sqlite3_finalize(statement);
    if (valid && exists)
    {
        sqlite3_stmt* indeterminate = nullptr;
        if (sqlite3_prepare_v2(database,
            "SELECT step_index, detail, resolution, reconciliation_evidence_ref, "
            "reconciliation_detail, resolved_at_unix "
            "FROM execution_indeterminate_records WHERE plan_sha256=?1 AND decision_id=?2;",
            -1, &indeterminate, nullptr) != SQLITE_OK)
            return false;
        const bool marker_bound = BindKey(indeterminate, key);
        const int marker_step = marker_bound ? sqlite3_step(indeterminate) : SQLITE_ERROR;
        if (marker_step == SQLITE_ROW)
        {
            const sqlite3_int64 index = sqlite3_column_int64(indeterminate, 0);
            const int resolution = sqlite3_column_int(indeterminate, 2);
            std::string detail;
            std::string evidence_ref;
            std::string verification_detail;
            const sqlite3_int64 resolved_at = sqlite3_column_int64(indeterminate, 5);
            valid = index >= 0 &&
                static_cast<std::size_t>(index) <= record.step_count &&
                ReadTextColumn(indeterminate, 1, detail) && ValidText(detail) &&
                resolution >= 0 && resolution <= 2 &&
                ReadTextColumn(indeterminate, 3, evidence_ref) &&
                ReadTextColumn(indeterminate, 4, verification_detail) &&
                ValidOptionalText(evidence_ref) &&
                ValidOptionalText(verification_detail);
            cognitive::ExecutionDispatchIntent dispatch_intent;
            const bool has_dispatch_intent =
                detail.compare(0, kDispatchIntentPrefix.size(), kDispatchIntentPrefix) == 0;
            if (valid && has_dispatch_intent)
            {
                valid = ParseDispatchIntentDetail(detail, dispatch_intent);
                if (valid)
                    record.dispatch_intent = dispatch_intent;
            }
            if (valid && resolution == 0)
            {
                valid = record.state == cognitive::ExecutionLedgerState::InProgress &&
                    static_cast<std::size_t>(index) == record.next_step_index &&
                    evidence_ref.empty() && verification_detail.empty() && resolved_at == 0 &&
                    record.failure_detail == detail &&
                    (!has_dispatch_intent ||
                        (dispatch_intent.state == cognitive::ExecutionDispatchIntentState::Pending ||
                         dispatch_intent.state == cognitive::ExecutionDispatchIntentState::Indeterminate));
                if (valid)
                {
                    record.state = cognitive::ExecutionLedgerState::Indeterminate;
                    record.indeterminate_step_index = static_cast<std::size_t>(index);
                }
            }
            else if (valid)
            {
                valid = record.state != cognitive::ExecutionLedgerState::InProgress &&
                    !evidence_ref.empty() && !verification_detail.empty() && resolved_at > 0 &&
                    (!has_dispatch_intent ||
                        (resolution == 1
                            ? dispatch_intent.state == cognitive::ExecutionDispatchIntentState::ReconciledCompleted
                            : dispatch_intent.state == cognitive::ExecutionDispatchIntentState::ReconciledNotCompleted));
                if (resolution == 1)
                {
                    const auto resolved_index = static_cast<std::size_t>(index);
                    if (resolved_index == record.step_count)
                        valid = valid && record.state == cognitive::ExecutionLedgerState::Completed &&
                            record.next_step_index == resolved_index && record.failure_detail.empty();
                    else if (resolved_index + 1 == record.step_count)
                        valid = valid && record.state == cognitive::ExecutionLedgerState::Completed &&
                            record.next_step_index == resolved_index + 1 && record.failure_detail.empty();
                    else
                        valid = valid && record.state == cognitive::ExecutionLedgerState::Failed &&
                            record.next_step_index == resolved_index + 1 &&
                            record.failure_detail == "indeterminate_operation_completed_but_remaining_steps_not_resumed";
                }
                else
                    valid = valid && record.state == cognitive::ExecutionLedgerState::Failed &&
                        record.next_step_index == static_cast<std::size_t>(index) &&
                        record.failure_detail == verification_detail;
                if (valid)
                {
                    record.indeterminate_step_index = static_cast<std::size_t>(index);
                    record.indeterminate_resolution =
                        static_cast<cognitive::ExecutionIndeterminateResolution>(resolution);
                    record.reconciliation_evidence_ref = std::move(evidence_ref);
                    record.reconciliation_detail = std::move(verification_detail);
                }
            }
        }
        else if (marker_step != SQLITE_DONE)
        {
            valid = false;
        }
        sqlite3_finalize(indeterminate);
    }
    return valid;
}

} // namespace

SqliteExecutionReplayLedger::SqliteExecutionReplayLedger(const std::string& database_path)
    : database_(OpenDatabase(database_path))
{
    ready_ = database_ != nullptr;
}

SqliteExecutionReplayLedger::~SqliteExecutionReplayLedger()
{
    Close();
}

void SqliteExecutionReplayLedger::Close() noexcept
{
    std::lock_guard lock(mutex_);
    ready_.store(false, std::memory_order_release);
    if (database_ != nullptr)
    {
        sqlite3_close_v2(database_);
        database_ = nullptr;
    }
}

bool SqliteExecutionReplayLedger::Ready() const noexcept
{
    return ready_.load(std::memory_order_acquire);
}

bool SqliteExecutionReplayLedger::Durable() const noexcept
{
    return ready_.load(std::memory_order_acquire);
}

ExecutionLedgerError SqliteExecutionReplayLedger::Claim(
    const ExecutionLedgerKey& key, std::size_t step_count)
{
    if (!ready_ || !ValidKey(key) || step_count == 0 ||
        step_count > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return ExecutionLedgerError::InvalidArgument;

    std::lock_guard lock(mutex_);
    if (!ready_.load(std::memory_order_acquire) || database_ == nullptr)
        return ExecutionLedgerError::StorageFailure;
    Transaction transaction(database_);
    if (!transaction.Active())
        return ExecutionLedgerError::StorageFailure;

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "INSERT INTO execution_sequences "
        "(plan_sha256, decision_id, state, step_count, next_step_index, failure_detail, created_at_unix, updated_at_unix) "
        "VALUES (?1, ?2, 0, ?3, 0, '', ?4, ?4);",
        -1, &statement, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;

    const auto now = static_cast<sqlite3_int64>(NowUnixSeconds());
    const bool bound = BindKey(statement, key) &&
        sqlite3_bind_int64(statement, 3, static_cast<sqlite3_int64>(step_count)) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 4, now) == SQLITE_OK;
    const int step = bound ? sqlite3_step(statement) : SQLITE_ERROR;
    const int extended = sqlite3_extended_errcode(database_);
    sqlite3_finalize(statement);

    if (step != SQLITE_DONE)
    {
        if ((extended & 0xff) == SQLITE_CONSTRAINT)
            return ExecutionLedgerError::AlreadyClaimed;
        return ExecutionLedgerError::StorageFailure;
    }
    return transaction.Commit() ? ExecutionLedgerError::Ok : ExecutionLedgerError::StorageFailure;
}

ExecutionLedgerError SqliteExecutionReplayLedger::RecordDispatchIntent(
    const ExecutionLedgerKey& key,
    std::size_t step_index,
    const cognitive::ExecutionDispatchIntent& intent)
{
    if (!ready_ || !ValidKey(key) ||
        step_index > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        !ValidText(intent.request_id, 256) ||
        !ValidText(intent.idempotency_key, 256) ||
        !ValidText(intent.adapter_id, 128) ||
        !ValidDigestHex(intent.descriptor_sha256) ||
        !ValidDigestHex(intent.payload_sha256) ||
        !ValidSha256Reference(intent.idempotency_key) ||
        intent.trust_generation == 0)
        return ExecutionLedgerError::InvalidArgument;

    auto pending_intent = intent;
    pending_intent.state = cognitive::ExecutionDispatchIntentState::Pending;
    const auto detail = DispatchIntentDetail(
        pending_intent, cognitive::ExecutionDispatchIntentState::Pending);
    if (!ValidText(detail))
        return ExecutionLedgerError::InvalidArgument;

    std::lock_guard lock(mutex_);
    if (!ready_.load(std::memory_order_acquire) || database_ == nullptr)
        return ExecutionLedgerError::StorageFailure;
    Transaction transaction(database_);
    if (!transaction.Active())
        return ExecutionLedgerError::StorageFailure;

    cognitive::ExecutionLedgerRecord record;
    bool exists = false;
    if (!ReadSequence(database_, key, record, exists))
        return ExecutionLedgerError::StorageFailure;
    if (!exists)
        return ExecutionLedgerError::NotFound;
    if (record.state != cognitive::ExecutionLedgerState::InProgress ||
        step_index != record.next_step_index || step_index >= record.step_count)
        return ExecutionLedgerError::InvalidState;

    const auto now = static_cast<sqlite3_int64>(NowUnixSeconds());
    sqlite3_stmt* update = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE execution_sequences SET failure_detail=?3, updated_at_unix=?4 "
        "WHERE plan_sha256=?1 AND decision_id=?2 AND state=0 AND next_step_index=?5;",
        -1, &update, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;
    const bool update_bound = BindKey(update, key) &&
        BindText(update, 3, detail) &&
        sqlite3_bind_int64(update, 4, now) == SQLITE_OK &&
        sqlite3_bind_int64(update, 5, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK;
    const int updated = update_bound ? sqlite3_step(update) : SQLITE_ERROR;
    const bool changed = updated == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(update);
    if (!changed)
        return updated == SQLITE_DONE ? ExecutionLedgerError::InvalidState
                                      : ExecutionLedgerError::StorageFailure;

    sqlite3_stmt* insert = nullptr;
    if (sqlite3_prepare_v2(database_,
        "INSERT INTO execution_indeterminate_records "
        "(plan_sha256, decision_id, step_index, detail, resolution, "
        "reconciliation_evidence_ref, reconciliation_detail, resolved_at_unix, created_at_unix) "
        "VALUES (?1, ?2, ?3, ?4, 0, '', '', 0, ?5);",
        -1, &insert, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;
    const bool insert_bound = BindKey(insert, key) &&
        sqlite3_bind_int64(insert, 3, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK &&
        BindText(insert, 4, detail) &&
        sqlite3_bind_int64(insert, 5, now) == SQLITE_OK;
    const int inserted = insert_bound ? sqlite3_step(insert) : SQLITE_ERROR;
    sqlite3_finalize(insert);
    if (inserted != SQLITE_DONE)
        return ExecutionLedgerError::Conflict;
    return transaction.Commit() ? ExecutionLedgerError::Ok : ExecutionLedgerError::StorageFailure;
}

ExecutionLedgerError SqliteExecutionReplayLedger::RecordVerifiedStep(
    const ExecutionLedgerKey& key,
    std::size_t step_index,
    const std::string& evidence_ref,
    const std::string& verification_detail)
{
    if (!ready_ || !ValidKey(key) || step_index > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        !ValidText(evidence_ref) || !ValidOptionalText(verification_detail))
        return ExecutionLedgerError::InvalidArgument;

    std::lock_guard lock(mutex_);
    if (!ready_.load(std::memory_order_acquire) || database_ == nullptr)
        return ExecutionLedgerError::StorageFailure;
    Transaction transaction(database_);
    if (!transaction.Active())
        return ExecutionLedgerError::StorageFailure;

    cognitive::ExecutionLedgerRecord record;
    bool exists = false;
    if (!ReadSequence(database_, key, record, exists))
        return ExecutionLedgerError::StorageFailure;
    if (!exists)
        return ExecutionLedgerError::NotFound;
    const bool pending_dispatch_intent =
        record.state == cognitive::ExecutionLedgerState::Indeterminate &&
        record.dispatch_intent.has_value() &&
        record.dispatch_intent->state == cognitive::ExecutionDispatchIntentState::Pending &&
        record.indeterminate_step_index == std::optional<std::size_t>(step_index);
    if (record.state != cognitive::ExecutionLedgerState::InProgress &&
        !pending_dispatch_intent)
        return ExecutionLedgerError::InvalidState;

    if (step_index < record.next_step_index)
    {
        sqlite3_stmt* previous = nullptr;
        if (sqlite3_prepare_v2(database_,
            "SELECT evidence_ref, verification_detail FROM execution_step_receipts "
            "WHERE plan_sha256=?1 AND decision_id=?2 AND step_index=?3;",
            -1, &previous, nullptr) != SQLITE_OK)
            return ExecutionLedgerError::StorageFailure;
        const bool bound = BindKey(previous, key) &&
            sqlite3_bind_int64(previous, 3, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK;
        const int step = bound ? sqlite3_step(previous) : SQLITE_ERROR;
        std::string stored_evidence;
        std::string stored_detail;
        const bool same = step == SQLITE_ROW &&
            ReadTextColumn(previous, 0, stored_evidence) &&
            ReadTextColumn(previous, 1, stored_detail) &&
            evidence_ref == stored_evidence &&
            verification_detail == stored_detail;
        sqlite3_finalize(previous);
        if (!same)
            return ExecutionLedgerError::Conflict;
        return transaction.Commit() ? ExecutionLedgerError::Ok : ExecutionLedgerError::StorageFailure;
    }

    if (step_index != record.next_step_index || step_index > record.step_count)
        return ExecutionLedgerError::InvalidState;

    sqlite3_stmt* insert = nullptr;
    if (sqlite3_prepare_v2(database_,
        "INSERT INTO execution_step_receipts "
        "(plan_sha256, decision_id, step_index, evidence_ref, verification_detail, created_at_unix) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6);",
        -1, &insert, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;

    const auto now = static_cast<sqlite3_int64>(NowUnixSeconds());
    const bool bound = BindKey(insert, key) &&
        sqlite3_bind_int64(insert, 3, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK &&
        BindText(insert, 4, evidence_ref) &&
        sqlite3_bind_text(insert, 5, verification_detail.c_str(),
            static_cast<int>(verification_detail.size()), SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_int64(insert, 6, now) == SQLITE_OK;
    const int inserted = bound ? sqlite3_step(insert) : SQLITE_ERROR;
    sqlite3_finalize(insert);
    if (inserted != SQLITE_DONE)
        return ExecutionLedgerError::StorageFailure;

    sqlite3_stmt* update = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE execution_sequences SET next_step_index=next_step_index+1, failure_detail='', updated_at_unix=?3 "
        "WHERE plan_sha256=?1 AND decision_id=?2 AND state=0 AND next_step_index=?4;",
        -1, &update, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;
    const bool update_bound = BindKey(update, key) &&
        sqlite3_bind_int64(update, 3, now) == SQLITE_OK &&
        sqlite3_bind_int64(update, 4, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK;
    const int updated = update_bound ? sqlite3_step(update) : SQLITE_ERROR;
    const bool changed = updated == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(update);
    if (!changed)
        return ExecutionLedgerError::StorageFailure;

    if (pending_dispatch_intent)
    {
        sqlite3_stmt* remove_intent = nullptr;
        if (sqlite3_prepare_v2(database_,
            "DELETE FROM execution_indeterminate_records WHERE "
            "plan_sha256=?1 AND decision_id=?2 AND step_index=?3 AND resolution=0;",
            -1, &remove_intent, nullptr) != SQLITE_OK)
            return ExecutionLedgerError::StorageFailure;
        const bool remove_bound = BindKey(remove_intent, key) &&
            sqlite3_bind_int64(remove_intent, 3, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK;
        const int removed = remove_bound ? sqlite3_step(remove_intent) : SQLITE_ERROR;
        const bool removed_one = removed == SQLITE_DONE && sqlite3_changes(database_) == 1;
        sqlite3_finalize(remove_intent);
        if (!removed_one)
            return ExecutionLedgerError::StorageFailure;
    }

    return transaction.Commit() ? ExecutionLedgerError::Ok : ExecutionLedgerError::StorageFailure;
}


ExecutionLedgerError SqliteExecutionReplayLedger::MarkIndeterminate(
    const ExecutionLedgerKey& key,
    std::size_t step_index,
    const std::string& detail)
{
    if (!ready_ || !ValidKey(key) ||
        step_index > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        !ValidText(detail))
        return ExecutionLedgerError::InvalidArgument;

    std::lock_guard lock(mutex_);
    if (!ready_.load(std::memory_order_acquire) || database_ == nullptr)
        return ExecutionLedgerError::StorageFailure;
    Transaction transaction(database_);
    if (!transaction.Active())
        return ExecutionLedgerError::StorageFailure;

    cognitive::ExecutionLedgerRecord record;
    bool exists = false;
    if (!ReadSequence(database_, key, record, exists))
        return ExecutionLedgerError::StorageFailure;
    if (!exists)
        return ExecutionLedgerError::NotFound;
    const bool pending_dispatch_intent =
        record.state == cognitive::ExecutionLedgerState::Indeterminate &&
        record.dispatch_intent.has_value() &&
        record.dispatch_intent->state == cognitive::ExecutionDispatchIntentState::Pending &&
        record.indeterminate_step_index == std::optional<std::size_t>(step_index);
    if ((record.state != cognitive::ExecutionLedgerState::InProgress &&
         !pending_dispatch_intent) ||
        step_index != record.next_step_index || step_index > record.step_count)
        return ExecutionLedgerError::InvalidState;

    const auto marker_detail = pending_dispatch_intent
        ? DispatchIntentDetail(*record.dispatch_intent,
            cognitive::ExecutionDispatchIntentState::Indeterminate, detail)
        : detail;

    sqlite3_stmt* update = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE execution_sequences SET failure_detail=?3, updated_at_unix=?4 "
        "WHERE plan_sha256=?1 AND decision_id=?2 AND state=0 AND next_step_index=?5;",
        -1, &update, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;
    const auto now = static_cast<sqlite3_int64>(NowUnixSeconds());
    const bool update_bound = BindKey(update, key) &&
        BindText(update, 3, marker_detail) &&
        sqlite3_bind_int64(update, 4, now) == SQLITE_OK &&
        sqlite3_bind_int64(update, 5, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK;
    const int updated = update_bound ? sqlite3_step(update) : SQLITE_ERROR;
    const bool changed = updated == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(update);
    if (!changed)
        return updated == SQLITE_DONE ? ExecutionLedgerError::InvalidState
                                      : ExecutionLedgerError::StorageFailure;

    if (pending_dispatch_intent)
    {
        sqlite3_stmt* update_marker = nullptr;
        if (sqlite3_prepare_v2(database_,
            "UPDATE execution_indeterminate_records SET detail=?3 "
            "WHERE plan_sha256=?1 AND decision_id=?2 AND step_index=?4 AND resolution=0;",
            -1, &update_marker, nullptr) != SQLITE_OK)
            return ExecutionLedgerError::StorageFailure;
        const bool marker_bound = BindKey(update_marker, key) &&
            BindText(update_marker, 3, marker_detail) &&
            sqlite3_bind_int64(update_marker, 4, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK;
        const int marker_updated = marker_bound ? sqlite3_step(update_marker) : SQLITE_ERROR;
        const bool marker_changed = marker_updated == SQLITE_DONE && sqlite3_changes(database_) == 1;
        sqlite3_finalize(update_marker);
        if (!marker_changed)
            return ExecutionLedgerError::StorageFailure;
        return transaction.Commit() ? ExecutionLedgerError::Ok : ExecutionLedgerError::StorageFailure;
    }

    sqlite3_stmt* insert = nullptr;
    if (sqlite3_prepare_v2(database_,
        "INSERT INTO execution_indeterminate_records "
        "(plan_sha256, decision_id, step_index, detail, resolution, "
        "reconciliation_evidence_ref, reconciliation_detail, resolved_at_unix, created_at_unix) "
        "VALUES (?1, ?2, ?3, ?4, 0, '', '', 0, ?5);",
        -1, &insert, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;
    const bool insert_bound = BindKey(insert, key) &&
        sqlite3_bind_int64(insert, 3, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK &&
        BindText(insert, 4, detail) &&
        sqlite3_bind_int64(insert, 5, now) == SQLITE_OK;
    const int inserted = insert_bound ? sqlite3_step(insert) : SQLITE_ERROR;
    sqlite3_finalize(insert);
    if (inserted != SQLITE_DONE)
        return ExecutionLedgerError::StorageFailure;

    return transaction.Commit() ? ExecutionLedgerError::Ok : ExecutionLedgerError::StorageFailure;
}

ExecutionLedgerError SqliteExecutionReplayLedger::ResolveIndeterminate(
    const ExecutionLedgerKey& key,
    std::size_t step_index,
    cognitive::ExecutionIndeterminateResolution resolution,
    const std::string& evidence_ref,
    const std::string& verification_detail)
{
    if (!ready_ || !ValidKey(key) ||
        step_index > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        !ValidText(evidence_ref) || !ValidText(verification_detail) ||
        (resolution != cognitive::ExecutionIndeterminateResolution::OperationCompleted &&
         resolution != cognitive::ExecutionIndeterminateResolution::OperationNotCompleted))
        return ExecutionLedgerError::InvalidArgument;

    std::lock_guard lock(mutex_);
    if (!ready_.load(std::memory_order_acquire) || database_ == nullptr)
        return ExecutionLedgerError::StorageFailure;
    Transaction transaction(database_);
    if (!transaction.Active())
        return ExecutionLedgerError::StorageFailure;

    cognitive::ExecutionLedgerRecord record;
    bool exists = false;
    if (!ReadSequence(database_, key, record, exists))
        return ExecutionLedgerError::StorageFailure;
    if (!exists)
        return ExecutionLedgerError::NotFound;
    if (record.state != cognitive::ExecutionLedgerState::Indeterminate ||
        !record.indeterminate_step_index.has_value() ||
        *record.indeterminate_step_index != step_index)
        return ExecutionLedgerError::InvalidState;

    const auto now = static_cast<sqlite3_int64>(NowUnixSeconds());
    const bool finalization_marker = step_index == record.step_count;
    if (resolution == cognitive::ExecutionIndeterminateResolution::OperationCompleted &&
        !finalization_marker)
    {
        sqlite3_stmt* receipt = nullptr;
        if (sqlite3_prepare_v2(database_,
            "INSERT INTO execution_step_receipts "
            "(plan_sha256, decision_id, step_index, evidence_ref, verification_detail, created_at_unix) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6);",
            -1, &receipt, nullptr) != SQLITE_OK)
            return ExecutionLedgerError::StorageFailure;
        const bool receipt_bound = BindKey(receipt, key) &&
            sqlite3_bind_int64(receipt, 3, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK &&
            BindText(receipt, 4, evidence_ref) &&
            BindText(receipt, 5, verification_detail) &&
            sqlite3_bind_int64(receipt, 6, now) == SQLITE_OK;
        const int inserted = receipt_bound ? sqlite3_step(receipt) : SQLITE_ERROR;
        sqlite3_finalize(receipt);
        if (inserted != SQLITE_DONE)
            return ExecutionLedgerError::StorageFailure;
    }

    sqlite3_stmt* update = nullptr;
    const char* update_sql = nullptr;
    if (resolution == cognitive::ExecutionIndeterminateResolution::OperationCompleted &&
        finalization_marker)
    {
        update_sql =
            "UPDATE execution_sequences SET state=1, failure_detail='', updated_at_unix=?3 "
            "WHERE plan_sha256=?1 AND decision_id=?2 AND state=0 AND next_step_index=?4 "
            "AND next_step_index=step_count AND EXISTS (SELECT 1 FROM execution_indeterminate_records "
            "WHERE plan_sha256=?1 AND decision_id=?2 AND step_index=?4 AND resolution=0);";
    }
    else if (resolution == cognitive::ExecutionIndeterminateResolution::OperationCompleted)
    {
        update_sql =
            "UPDATE execution_sequences SET "
            "state=CASE WHEN next_step_index+1=step_count THEN 1 ELSE 2 END, "
            "next_step_index=next_step_index+1, "
            "failure_detail=CASE WHEN next_step_index+1=step_count THEN '' "
            "ELSE 'indeterminate_operation_completed_but_remaining_steps_not_resumed' END, "
            "updated_at_unix=?3 "
            "WHERE plan_sha256=?1 AND decision_id=?2 AND state=0 AND next_step_index=?4 "
            "AND EXISTS (SELECT 1 FROM execution_indeterminate_records "
            "WHERE plan_sha256=?1 AND decision_id=?2 AND step_index=?4 AND resolution=0);";
    }
    else
    {
        update_sql =
            "UPDATE execution_sequences SET state=2, failure_detail=?3, updated_at_unix=?4 "
            "WHERE plan_sha256=?1 AND decision_id=?2 AND state=0 AND next_step_index=?5 "
            "AND EXISTS (SELECT 1 FROM execution_indeterminate_records "
            "WHERE plan_sha256=?1 AND decision_id=?2 AND step_index=?5 AND resolution=0);";
    }

    if (sqlite3_prepare_v2(database_, update_sql, -1, &update, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;
    bool update_bound = BindKey(update, key);
    if (resolution == cognitive::ExecutionIndeterminateResolution::OperationCompleted)
    {
        update_bound = update_bound &&
            sqlite3_bind_int64(update, 3, now) == SQLITE_OK &&
            sqlite3_bind_int64(update, 4, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK;
    }
    else
    {
        update_bound = update_bound &&
            BindText(update, 3, verification_detail) &&
            sqlite3_bind_int64(update, 4, now) == SQLITE_OK &&
            sqlite3_bind_int64(update, 5, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK;
    }
    const int updated = update_bound ? sqlite3_step(update) : SQLITE_ERROR;
    const bool changed = updated == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(update);
    if (!changed)
        return updated == SQLITE_DONE ? ExecutionLedgerError::InvalidState
                                      : ExecutionLedgerError::StorageFailure;

    auto resolved_marker_detail = record.failure_detail;
    if (record.dispatch_intent.has_value())
    {
        const auto state = resolution == cognitive::ExecutionIndeterminateResolution::OperationCompleted
            ? cognitive::ExecutionDispatchIntentState::ReconciledCompleted
            : cognitive::ExecutionDispatchIntentState::ReconciledNotCompleted;
        resolved_marker_detail = DispatchIntentDetail(
            *record.dispatch_intent, state, verification_detail);
    }

    sqlite3_stmt* resolve = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE execution_indeterminate_records SET resolution=?3, "
        "reconciliation_evidence_ref=?4, reconciliation_detail=?5, resolved_at_unix=?6, detail=?8 "
        "WHERE plan_sha256=?1 AND decision_id=?2 AND step_index=?7 AND resolution=0;",
        -1, &resolve, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;
    const bool resolve_bound = BindKey(resolve, key) &&
        sqlite3_bind_int(resolve, 3, static_cast<int>(resolution)) == SQLITE_OK &&
        BindText(resolve, 4, evidence_ref) &&
        BindText(resolve, 5, verification_detail) &&
        sqlite3_bind_int64(resolve, 6, now) == SQLITE_OK &&
        sqlite3_bind_int64(resolve, 7, static_cast<sqlite3_int64>(step_index)) == SQLITE_OK &&
        BindText(resolve, 8, resolved_marker_detail);
    const int resolved = resolve_bound ? sqlite3_step(resolve) : SQLITE_ERROR;
    const bool resolved_one = resolved == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(resolve);
    if (!resolved_one)
        return resolved == SQLITE_DONE ? ExecutionLedgerError::InvalidState
                                       : ExecutionLedgerError::StorageFailure;

    return transaction.Commit() ? ExecutionLedgerError::Ok : ExecutionLedgerError::StorageFailure;
}

ExecutionLedgerError SqliteExecutionReplayLedger::Complete(const ExecutionLedgerKey& key)
{
    if (!ready_ || !ValidKey(key))
        return ExecutionLedgerError::InvalidArgument;

    std::lock_guard lock(mutex_);
    if (!ready_.load(std::memory_order_acquire) || database_ == nullptr)
        return ExecutionLedgerError::StorageFailure;
    Transaction transaction(database_);
    if (!transaction.Active())
        return ExecutionLedgerError::StorageFailure;

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE execution_sequences SET state=1, updated_at_unix=?3 "
        "WHERE plan_sha256=?1 AND decision_id=?2 AND state=0 AND next_step_index=step_count "
        "AND (SELECT COUNT(*) FROM execution_step_receipts "
        "WHERE plan_sha256=?1 AND decision_id=?2)=step_count "
        "AND NOT EXISTS (SELECT 1 FROM execution_indeterminate_records "
        "WHERE plan_sha256=?1 AND decision_id=?2 AND resolution=0);",
        -1, &statement, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;
    const bool bound = BindKey(statement, key) &&
        sqlite3_bind_int64(statement, 3, static_cast<sqlite3_int64>(NowUnixSeconds())) == SQLITE_OK;
    const int step = bound ? sqlite3_step(statement) : SQLITE_ERROR;
    const bool changed = step == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    if (step != SQLITE_DONE)
        return ExecutionLedgerError::StorageFailure;
    if (!changed)
        return ExecutionLedgerError::InvalidState;
    return transaction.Commit() ? ExecutionLedgerError::Ok : ExecutionLedgerError::StorageFailure;
}

ExecutionLedgerError SqliteExecutionReplayLedger::Fail(
    const ExecutionLedgerKey& key, const std::string& detail)
{
    if (!ready_ || !ValidKey(key) || !ValidOptionalText(detail))
        return ExecutionLedgerError::InvalidArgument;

    std::lock_guard lock(mutex_);
    if (!ready_.load(std::memory_order_acquire) || database_ == nullptr)
        return ExecutionLedgerError::StorageFailure;
    Transaction transaction(database_);
    if (!transaction.Active())
        return ExecutionLedgerError::StorageFailure;

    cognitive::ExecutionLedgerRecord record;
    bool exists = false;
    if (!ReadSequence(database_, key, record, exists))
        return ExecutionLedgerError::StorageFailure;
    if (!exists)
        return ExecutionLedgerError::NotFound;
    const bool pending_dispatch_intent =
        record.state == cognitive::ExecutionLedgerState::Indeterminate &&
        record.dispatch_intent.has_value() &&
        record.dispatch_intent->state == cognitive::ExecutionDispatchIntentState::Pending &&
        record.indeterminate_step_index == std::optional<std::size_t>(record.next_step_index);
    if (record.state != cognitive::ExecutionLedgerState::InProgress &&
        !pending_dispatch_intent)
        return ExecutionLedgerError::InvalidState;

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE execution_sequences SET state=2, failure_detail=?3, updated_at_unix=?4 "
        "WHERE plan_sha256=?1 AND decision_id=?2 AND state=0;",
        -1, &statement, nullptr) != SQLITE_OK)
        return ExecutionLedgerError::StorageFailure;
    const bool bound = BindKey(statement, key) &&
        sqlite3_bind_text(statement, 3, detail.c_str(),
            static_cast<int>(detail.size()), SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 4, static_cast<sqlite3_int64>(NowUnixSeconds())) == SQLITE_OK;
    const int step = bound ? sqlite3_step(statement) : SQLITE_ERROR;
    const bool changed = step == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    if (step != SQLITE_DONE)
        return ExecutionLedgerError::StorageFailure;
    if (!changed)
        return ExecutionLedgerError::InvalidState;
    if (pending_dispatch_intent)
    {
        sqlite3_stmt* remove_intent = nullptr;
        if (sqlite3_prepare_v2(database_,
            "DELETE FROM execution_indeterminate_records WHERE "
            "plan_sha256=?1 AND decision_id=?2 AND resolution=0;",
            -1, &remove_intent, nullptr) != SQLITE_OK)
            return ExecutionLedgerError::StorageFailure;
        const bool remove_bound = BindKey(remove_intent, key);
        const int removed = remove_bound ? sqlite3_step(remove_intent) : SQLITE_ERROR;
        const bool removed_one = removed == SQLITE_DONE && sqlite3_changes(database_) == 1;
        sqlite3_finalize(remove_intent);
        if (!removed_one)
            return ExecutionLedgerError::StorageFailure;
    }
    return transaction.Commit() ? ExecutionLedgerError::Ok : ExecutionLedgerError::StorageFailure;
}

cognitive::ExecutionLedgerReadResult SqliteExecutionReplayLedger::Read(
    const ExecutionLedgerKey& key) const
{
    cognitive::ExecutionLedgerReadResult result;
    if (!ValidKey(key))
    {
        result.error = ExecutionLedgerError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!ready_.load(std::memory_order_acquire) || database_ == nullptr)
    {
        result.error = ExecutionLedgerError::StorageFailure;
        return result;
    }
    Transaction snapshot(database_, false);
    if (!snapshot.Active())
    {
        result.error = ExecutionLedgerError::StorageFailure;
        return result;
    }
    cognitive::ExecutionLedgerRecord record;
    bool exists = false;
    if (!ReadSequence(database_, key, record, exists))
    {
        result.error = ExecutionLedgerError::StorageFailure;
        return result;
    }
    if (!exists)
    {
        result.error = ExecutionLedgerError::NotFound;
        return result;
    }
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "SELECT step_index, evidence_ref, verification_detail "
        "FROM execution_step_receipts WHERE plan_sha256=?1 AND decision_id=?2 "
        "ORDER BY step_index;",
        -1, &statement, nullptr) != SQLITE_OK)
    {
        result.error = ExecutionLedgerError::StorageFailure;
        return result;
    }
    const bool bound = BindKey(statement, key);
    bool valid = bound;
    while (valid)
    {
        const int step = sqlite3_step(statement);
        if (step == SQLITE_DONE)
            break;
        if (step != SQLITE_ROW)
        {
            valid = false;
            break;
        }
        const auto index = sqlite3_column_int64(statement, 0);
        if (index < 0 || static_cast<std::size_t>(index) != record.verified_steps.size())
        {
            valid = false;
            break;
        }
        cognitive::ExecutionLedgerStepRecord step_record;
        step_record.step_index = static_cast<std::size_t>(index);
        if (!ReadTextColumn(statement, 1, step_record.evidence_ref) ||
            !ReadTextColumn(statement, 2, step_record.verification_detail))
        {
            valid = false;
            break;
        }
        if (!ValidText(step_record.evidence_ref) ||
            !ValidOptionalText(step_record.verification_detail))
        {
            valid = false;
            break;
        }
        record.verified_steps.push_back(std::move(step_record));
    }
    sqlite3_finalize(statement);
    if (!valid || record.verified_steps.size() != record.next_step_index)
    {
        result.error = ExecutionLedgerError::StorageFailure;
        return result;
    }
    if (!snapshot.Commit())
    {
        result.error = ExecutionLedgerError::StorageFailure;
        return result;
    }
    result.record = std::move(record);
    return result;
}

} // namespace sovereign::executor
