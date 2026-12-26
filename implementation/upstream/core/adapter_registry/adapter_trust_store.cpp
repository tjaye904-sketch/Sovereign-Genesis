#include "adapter_registry.hpp"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <limits>
#include <string_view>
#include <utility>
#include <sys/stat.h>
#include <unistd.h>

#include <sqlite3.h>

namespace sovereign::adapter_registry
{
namespace
{

AdapterError Error(AdapterErrorCode code, const char* detail)
{
    return AdapterError{code, adapters::AdapterDispatchState::NotDispatched, false, detail};
}

bool ValidText(const std::string& value, std::size_t maximum)
{
    return !value.empty() && value.size() <= maximum &&
        value.find('\0') == std::string::npos;
}

bool IsSha256(const std::string& value)
{
    return value.size() == 64 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return (ch >= '0' && ch <= '9') ||
                (ch >= 'a' && ch <= 'f') ||
                (ch >= 'A' && ch <= 'F');
        });
}

bool IsDecisionReference(const std::string& value)
{
    return value.size() == 32 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return (ch >= '0' && ch <= '9') ||
                (ch >= 'a' && ch <= 'f') ||
                (ch >= 'A' && ch <= 'F');
        });
}

bool ValidStoredRecord(const AdapterTrustRecord& record)
{
    const bool known_state =
        record.revocation == AdapterRevocationState::Active ||
        record.revocation == AdapterRevocationState::Suspended ||
        record.revocation == AdapterRevocationState::Revoked ||
        record.revocation == AdapterRevocationState::Expired;

    return ValidText(record.adapter_id, 128) &&
        IsSha256(record.descriptor_sha256) &&
        record.trust_reference == adapters::ComputeAdapterTrustReference(
            record.adapter_id, record.generation, record.descriptor_sha256) &&
        record.minimum_contract_major > 0 && known_state &&
        record.expires_at_unix_seconds > 0 &&
        record.generation > 0 &&
        record.generation <= static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()) &&
        IsDecisionReference(record.owner_decision_ref) &&
        record.enrolled_at_unix_seconds > 0 &&
        record.updated_at_unix_seconds >= record.enrolled_at_unix_seconds;
}

bool ValidRecord(const AdapterTrustRecord& record, std::uint64_t now)
{
    return ValidStoredRecord(record) &&
        (record.revocation == AdapterRevocationState::Active ||
         record.revocation == AdapterRevocationState::Suspended) &&
        record.expires_at_unix_seconds > now &&
        record.enrolled_at_unix_seconds <= now &&
        record.updated_at_unix_seconds <= now;
}

bool Exec(sqlite3* database, const char* sql)
{
    char* error = nullptr;
    const int result = sqlite3_exec(database, sql, nullptr, nullptr, &error);
    if (error != nullptr)
        sqlite3_free(error);
    return result == SQLITE_OK;
}

bool ConfigureDatabase(sqlite3* database)
{
    int defensive = 0;
    if (sqlite3_db_config(database, SQLITE_DBCONFIG_DEFENSIVE, 1, &defensive) != SQLITE_OK ||
        defensive != 1 || sqlite3_busy_timeout(database, 5000) != SQLITE_OK)
        return false;
    if (!Exec(database, "PRAGMA journal_mode=WAL;") ||
        !Exec(database, "PRAGMA synchronous=FULL;") ||
        !Exec(database, "PRAGMA foreign_keys=ON;") ||
        !Exec(database, "PRAGMA trusted_schema=OFF;") ||
        !Exec(database, "PRAGMA secure_delete=ON;"))
        return false;

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database, "PRAGMA quick_check", -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool valid = sqlite3_step(statement) == SQLITE_ROW &&
        sqlite3_column_text(statement, 0) != nullptr &&
        std::string(reinterpret_cast<const char*>(sqlite3_column_text(statement, 0))) == "ok";
    sqlite3_finalize(statement);
    return valid;
}

bool InitializeSchema(sqlite3* database)
{
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database, "PRAGMA user_version", -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool read = sqlite3_step(statement) == SQLITE_ROW;
    const int version = read ? sqlite3_column_int(statement, 0) : -1;
    sqlite3_finalize(statement);
    if (!read || version < 0 || version > 1)
        return false;
    if (version == 1)
        return true;

    if (!Exec(database,
        "BEGIN IMMEDIATE;"
        "CREATE TABLE adapter_trust_records("
        " adapter_id TEXT PRIMARY KEY,"
        " descriptor_sha256 TEXT NOT NULL CHECK(length(descriptor_sha256)=64),"
        " trust_reference TEXT NOT NULL UNIQUE,"
        " minimum_contract_major INTEGER NOT NULL CHECK(minimum_contract_major>0),"
        " minimum_contract_minor INTEGER NOT NULL CHECK(minimum_contract_minor>=0),"
        " revocation INTEGER NOT NULL CHECK(revocation BETWEEN 0 AND 4),"
        " expires_at_unix INTEGER NOT NULL CHECK(expires_at_unix>0),"
        " generation INTEGER NOT NULL CHECK(generation>0),"
        " owner_decision_ref TEXT NOT NULL,"
        " enrolled_at_unix INTEGER NOT NULL CHECK(enrolled_at_unix>0),"
        " updated_at_unix INTEGER NOT NULL CHECK(updated_at_unix>=enrolled_at_unix));"
        "CREATE TABLE adapter_trust_events("
        " event_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " adapter_id TEXT NOT NULL,"
        " generation INTEGER NOT NULL CHECK(generation>0),"
        " action TEXT NOT NULL,"
        " previous_descriptor_sha256 TEXT NOT NULL,"
        " current_descriptor_sha256 TEXT NOT NULL,"
        " revocation INTEGER NOT NULL CHECK(revocation BETWEEN 0 AND 4),"
        " owner_decision_ref TEXT NOT NULL,"
        " occurred_at_unix INTEGER NOT NULL CHECK(occurred_at_unix>0),"
        " UNIQUE(adapter_id,generation));"
        "CREATE INDEX adapter_trust_events_adapter_idx"
        " ON adapter_trust_events(adapter_id,generation);"
        "PRAGMA user_version=1;"
        "COMMIT;"))
    {
        static_cast<void>(Exec(database, "ROLLBACK;"));
        return false;
    }
    return true;
}

sqlite3* OpenDatabase(const std::string& path)
{
    if (!ValidText(path, 4096))
        return nullptr;

    std::error_code ec;
    const std::filesystem::path database_path(path);
    const auto parent = database_path.parent_path().empty()
        ? std::filesystem::current_path(ec) : database_path.parent_path();
    if (ec)
        return nullptr;
    std::filesystem::create_directories(parent, ec);
    if (ec)
        return nullptr;

    struct stat parent_metadata {};
    if (lstat(parent.c_str(), &parent_metadata) != 0 ||
        !S_ISDIR(parent_metadata.st_mode) ||
        S_ISLNK(parent_metadata.st_mode) ||
        parent_metadata.st_uid != geteuid() ||
        (parent_metadata.st_mode & 0022) != 0)
        return nullptr;

    struct stat before {};
    errno = 0;
    const int before_result = lstat(path.c_str(), &before);
    if (before_result == 0 && (!S_ISREG(before.st_mode) || S_ISLNK(before.st_mode)))
        return nullptr;
    if (before_result != 0 && errno != ENOENT)
        return nullptr;

    sqlite3* database = nullptr;
    if (sqlite3_open_v2(path.c_str(), &database,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_NOFOLLOW,
            nullptr) != SQLITE_OK)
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
        after.st_uid != geteuid() ||
        (after.st_mode & 0077) != 0 ||
        (before.st_ino != 0 &&
            (before.st_ino != after.st_ino || before.st_dev != after.st_dev)) ||
        !ConfigureDatabase(database) ||
        !InitializeSchema(database))
    {
        sqlite3_close(database);
        return nullptr;
    }
    return database;
}

bool BindText(sqlite3_stmt* statement, int index, const std::string& value)
{
    return sqlite3_bind_text(statement, index, value.c_str(),
        static_cast<int>(value.size()), SQLITE_TRANSIENT) == SQLITE_OK;
}

std::string ColumnText(sqlite3_stmt* statement, int index)
{
    const auto* value = sqlite3_column_text(statement, index);
    return value == nullptr ? std::string{} :
        std::string(reinterpret_cast<const char*>(value));
}

bool BindRecord(sqlite3_stmt* statement, const AdapterTrustRecord& record)
{
    return BindText(statement, 1, record.adapter_id) &&
        BindText(statement, 2, record.descriptor_sha256) &&
        BindText(statement, 3, record.trust_reference) &&
        sqlite3_bind_int(statement, 4, record.minimum_contract_major) == SQLITE_OK &&
        sqlite3_bind_int(statement, 5, record.minimum_contract_minor) == SQLITE_OK &&
        sqlite3_bind_int(statement, 6, static_cast<int>(record.revocation)) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 7, static_cast<sqlite3_int64>(record.expires_at_unix_seconds)) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 8, static_cast<sqlite3_int64>(record.generation)) == SQLITE_OK &&
        BindText(statement, 9, record.owner_decision_ref) &&
        sqlite3_bind_int64(statement, 10, static_cast<sqlite3_int64>(record.enrolled_at_unix_seconds)) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 11, static_cast<sqlite3_int64>(record.updated_at_unix_seconds)) == SQLITE_OK;
}

AdapterTrustRecord ReadRecord(sqlite3_stmt* statement)
{
    AdapterTrustRecord record;
    record.adapter_id = ColumnText(statement, 0);
    record.descriptor_sha256 = ColumnText(statement, 1);
    record.trust_reference = ColumnText(statement, 2);
    record.minimum_contract_major = static_cast<std::uint16_t>(sqlite3_column_int(statement, 3));
    record.minimum_contract_minor = static_cast<std::uint16_t>(sqlite3_column_int(statement, 4));
    record.revocation = static_cast<AdapterRevocationState>(sqlite3_column_int(statement, 5));
    record.expires_at_unix_seconds = static_cast<std::uint64_t>(sqlite3_column_int64(statement, 6));
    record.generation = static_cast<std::uint64_t>(sqlite3_column_int64(statement, 7));
    record.owner_decision_ref = ColumnText(statement, 8);
    record.enrolled_at_unix_seconds = static_cast<std::uint64_t>(sqlite3_column_int64(statement, 9));
    record.updated_at_unix_seconds = static_cast<std::uint64_t>(sqlite3_column_int64(statement, 10));
    return record;
}

bool InsertEvent(
    sqlite3* database,
    const AdapterTrustRecord& record,
    const std::string& action,
    const std::string& previous_digest,
    std::uint64_t now)
{
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database,
        "INSERT INTO adapter_trust_events(adapter_id,generation,action,"
        "previous_descriptor_sha256,current_descriptor_sha256,revocation,"
        "owner_decision_ref,occurred_at_unix) VALUES(?1,?2,?3,?4,?5,?6,?7,?8)",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;

    const bool bound = BindText(statement, 1, record.adapter_id) &&
        sqlite3_bind_int64(statement, 2, static_cast<sqlite3_int64>(record.generation)) == SQLITE_OK &&
        BindText(statement, 3, action) &&
        BindText(statement, 4, previous_digest) &&
        BindText(statement, 5, record.descriptor_sha256) &&
        sqlite3_bind_int(statement, 6, static_cast<int>(record.revocation)) == SQLITE_OK &&
        BindText(statement, 7, record.owner_decision_ref) &&
        sqlite3_bind_int64(statement, 8, static_cast<sqlite3_int64>(now)) == SQLITE_OK;
    const bool inserted = bound && sqlite3_step(statement) == SQLITE_DONE;
    sqlite3_finalize(statement);
    return inserted;
}

class Transaction
{
public:
    explicit Transaction(sqlite3* database) : database_(database)
    {
        active_ = Exec(database_, "BEGIN IMMEDIATE;");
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

bool ValidRevocationTransition(
    AdapterRevocationState current,
    AdapterRevocationState next)
{
    if (next == AdapterRevocationState::Suspended)
        return current == AdapterRevocationState::Active;
    if (next == AdapterRevocationState::Active)
        return current == AdapterRevocationState::Suspended;
    if (next == AdapterRevocationState::Revoked)
        return current == AdapterRevocationState::Active ||
            current == AdapterRevocationState::Suspended;
    return false;
}

} // namespace

SqliteAdapterTrustStore::SqliteAdapterTrustStore(const std::string& database_path)
    : database_(OpenDatabase(database_path))
{
    ready_ = database_ != nullptr;
}

SqliteAdapterTrustStore::~SqliteAdapterTrustStore()
{
    if (database_ != nullptr)
        sqlite3_close(database_);
}

bool SqliteAdapterTrustStore::Ready() const noexcept
{
    return ready_;
}

bool SqliteAdapterTrustStore::Durable() const noexcept
{
    return ready_ && database_ != nullptr;
}

std::expected<AdapterTrustRecord, AdapterError>
SqliteAdapterTrustStore::Resolve(const std::string& adapter_id) const
{
    if (!ready_ || !ValidText(adapter_id, 128))
        return std::unexpected(Error(AdapterErrorCode::InvalidRequest, "invalid adapter identity or closed trust store"));

    AdapterTrustRecord record;
    {
        std::lock_guard lock(mutex_);
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(database_,
            "SELECT adapter_id,descriptor_sha256,trust_reference,minimum_contract_major,"
            "minimum_contract_minor,revocation,expires_at_unix,generation,owner_decision_ref,"
            "enrolled_at_unix,updated_at_unix FROM adapter_trust_records WHERE adapter_id=?1",
            -1, &statement, nullptr) != SQLITE_OK)
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "cannot prepare adapter trust lookup"));

        const bool bound = BindText(statement, 1, adapter_id);
        const int step = bound ? sqlite3_step(statement) : SQLITE_ERROR;
        if (step == SQLITE_ROW)
            record = ReadRecord(statement);
        sqlite3_finalize(statement);
        if (step == SQLITE_DONE)
            return std::unexpected(Error(AdapterErrorCode::Untrusted, "adapter has no Core trust pin"));
        if (step != SQLITE_ROW)
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust lookup failed"));
    }

    if (!ValidStoredRecord(record))
        return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust record failed structural validation"));

    const auto history = History(adapter_id);
    if (!history || history->empty())
        return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust record has no valid mutation history"));
    const auto& latest = history->back();
    if (latest.generation != record.generation ||
        latest.current_descriptor_sha256 != record.descriptor_sha256 ||
        latest.revocation != record.revocation ||
        latest.owner_decision_ref != record.owner_decision_ref ||
        latest.occurred_at_unix_seconds != record.updated_at_unix_seconds)
        return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust record does not match its mutation history"));

    return record;
}

std::expected<std::vector<AdapterTrustRecord>, AdapterError>
SqliteAdapterTrustStore::List() const
{
    if (!ready_)
        return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust store is not ready"));

    std::vector<AdapterTrustRecord> records;
    {
        std::lock_guard lock(mutex_);
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(database_,
            "SELECT adapter_id,descriptor_sha256,trust_reference,minimum_contract_major,"
            "minimum_contract_minor,revocation,expires_at_unix,generation,owner_decision_ref,"
            "enrolled_at_unix,updated_at_unix FROM adapter_trust_records ORDER BY adapter_id",
            -1, &statement, nullptr) != SQLITE_OK)
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "cannot prepare adapter trust listing"));

        int step = SQLITE_ROW;
        while ((step = sqlite3_step(statement)) == SQLITE_ROW)
            records.push_back(ReadRecord(statement));
        sqlite3_finalize(statement);
        if (step != SQLITE_DONE)
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust listing failed"));
    }

    for (const auto& record : records)
    {
        if (!ValidStoredRecord(record))
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust listing contains a malformed record"));
        const auto history = History(record.adapter_id);
        if (!history || history->empty())
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust listing contains a record without valid history"));
        const auto& latest = history->back();
        if (latest.generation != record.generation ||
            latest.current_descriptor_sha256 != record.descriptor_sha256 ||
            latest.revocation != record.revocation ||
            latest.owner_decision_ref != record.owner_decision_ref ||
            latest.occurred_at_unix_seconds != record.updated_at_unix_seconds)
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust listing record/history mismatch"));
    }
    return records;
}

std::expected<std::vector<AdapterTrustHistoryEvent>, AdapterError>
SqliteAdapterTrustStore::History(const std::string& adapter_id) const
{
    if (!ready_ || !ValidText(adapter_id, 128))
        return std::unexpected(Error(AdapterErrorCode::InvalidRequest, "invalid adapter identity or closed trust store"));

    std::lock_guard lock(mutex_);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "SELECT adapter_id,generation,action,previous_descriptor_sha256,"
        "current_descriptor_sha256,revocation,owner_decision_ref,occurred_at_unix "
        "FROM adapter_trust_events WHERE adapter_id=?1 ORDER BY generation",
        -1, &statement, nullptr) != SQLITE_OK)
        return std::unexpected(Error(AdapterErrorCode::StorageFailure, "cannot prepare adapter trust history"));

    const bool bound = BindText(statement, 1, adapter_id);
    std::vector<AdapterTrustHistoryEvent> events;
    int step = bound ? SQLITE_ROW : SQLITE_ERROR;
    while (bound && (step = sqlite3_step(statement)) == SQLITE_ROW)
    {
        AdapterTrustHistoryEvent event;
        event.adapter_id = ColumnText(statement, 0);
        event.generation = static_cast<std::uint64_t>(sqlite3_column_int64(statement, 1));
        event.action = ColumnText(statement, 2);
        event.previous_descriptor_sha256 = ColumnText(statement, 3);
        event.current_descriptor_sha256 = ColumnText(statement, 4);
        event.revocation = static_cast<AdapterRevocationState>(sqlite3_column_int(statement, 5));
        event.owner_decision_ref = ColumnText(statement, 6);
        event.occurred_at_unix_seconds = static_cast<std::uint64_t>(sqlite3_column_int64(statement, 7));
        events.push_back(std::move(event));
    }
    sqlite3_finalize(statement);
    if (!bound || step != SQLITE_DONE)
        return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust history read failed"));

    for (std::size_t index = 0; index < events.size(); ++index)
    {
        const auto& event = events[index];
        if (event.adapter_id != adapter_id ||
            event.generation != static_cast<std::uint64_t>(index + 1) ||
            !IsSha256(event.current_descriptor_sha256) ||
            !IsDecisionReference(event.owner_decision_ref) ||
            event.occurred_at_unix_seconds == 0)
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust history contains malformed or replayed generations"));

        if (index == 0)
        {
            if (event.action != "enrolled" ||
                !event.previous_descriptor_sha256.empty() ||
                event.revocation != AdapterRevocationState::Active)
                return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust history has an invalid enrollment event"));
            continue;
        }

        const auto& previous = events[index - 1];
        if (event.previous_descriptor_sha256 != previous.current_descriptor_sha256 ||
            event.occurred_at_unix_seconds < previous.occurred_at_unix_seconds)
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust history chain is discontinuous"));

        const bool digest_unchanged =
            event.current_descriptor_sha256 == previous.current_descriptor_sha256;
        const bool valid_transition =
            (event.action == "replaced" && !digest_unchanged &&
                event.revocation == previous.revocation &&
                (event.revocation == AdapterRevocationState::Active ||
                 event.revocation == AdapterRevocationState::Suspended)) ||
            (event.action == "suspended" && digest_unchanged &&
                previous.revocation == AdapterRevocationState::Active &&
                event.revocation == AdapterRevocationState::Suspended) ||
            (event.action == "reinstated" && digest_unchanged &&
                previous.revocation == AdapterRevocationState::Suspended &&
                event.revocation == AdapterRevocationState::Active) ||
            (event.action == "revoked" && digest_unchanged &&
                (previous.revocation == AdapterRevocationState::Active ||
                 previous.revocation == AdapterRevocationState::Suspended) &&
                event.revocation == AdapterRevocationState::Revoked) ||
            (event.action == "expired" && digest_unchanged &&
                (previous.revocation == AdapterRevocationState::Active ||
                 previous.revocation == AdapterRevocationState::Suspended) &&
                event.revocation == AdapterRevocationState::Expired);
        if (!valid_transition)
            return std::unexpected(Error(AdapterErrorCode::StorageFailure, "adapter trust history contains an invalid state transition"));
    }
    return events;
}

bool SqliteAdapterTrustStore::Enroll(
    const AdapterTrustRecord& record,
    std::uint64_t now_unix_seconds)
{
    if (!ready_ || !ValidRecord(record, now_unix_seconds) ||
        record.revocation != AdapterRevocationState::Active || record.generation != 1)
        return false;

    std::lock_guard lock(mutex_);
    Transaction transaction(database_);
    if (!transaction.Active())
        return false;

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "INSERT INTO adapter_trust_records(adapter_id,descriptor_sha256,trust_reference,"
        "minimum_contract_major,minimum_contract_minor,revocation,expires_at_unix,generation,"
        "owner_decision_ref,enrolled_at_unix,updated_at_unix)"
        " VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11)",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound = BindRecord(statement, record);
    const bool inserted = bound && sqlite3_step(statement) == SQLITE_DONE;
    sqlite3_finalize(statement);
    if (!inserted || !InsertEvent(database_, record, "enrolled", "", now_unix_seconds))
        return false;
    return transaction.Commit();
}

bool SqliteAdapterTrustStore::Replace(
    const std::string& adapter_id,
    std::uint64_t expected_generation,
    const std::string& expected_descriptor_sha256,
    const AdapterTrustRecord& replacement,
    std::uint64_t now_unix_seconds)
{
    if (!ready_ || !ValidText(adapter_id, 128) ||
        expected_generation == static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()) ||
        replacement.adapter_id != adapter_id ||
        !ValidRecord(replacement, now_unix_seconds) ||
        replacement.generation != expected_generation + 1)
        return false;

    std::lock_guard lock(mutex_);
    Transaction transaction(database_);
    if (!transaction.Active())
        return false;

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE adapter_trust_records SET descriptor_sha256=?1,trust_reference=?2,"
        "minimum_contract_major=?3,minimum_contract_minor=?4,revocation=?5,"
        "expires_at_unix=?6,generation=?7,owner_decision_ref=?8,updated_at_unix=?9 "
        "WHERE adapter_id=?10 AND generation=?11 AND descriptor_sha256=?12 "
        "AND revocation IN(1,2) AND revocation=?13 AND updated_at_unix<=?14",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;

    const bool bound =
        BindText(statement, 1, replacement.descriptor_sha256) &&
        BindText(statement, 2, replacement.trust_reference) &&
        sqlite3_bind_int(statement, 3, replacement.minimum_contract_major) == SQLITE_OK &&
        sqlite3_bind_int(statement, 4, replacement.minimum_contract_minor) == SQLITE_OK &&
        sqlite3_bind_int(statement, 5, static_cast<int>(replacement.revocation)) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 6, static_cast<sqlite3_int64>(replacement.expires_at_unix_seconds)) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 7, static_cast<sqlite3_int64>(replacement.generation)) == SQLITE_OK &&
        BindText(statement, 8, replacement.owner_decision_ref) &&
        sqlite3_bind_int64(statement, 9, static_cast<sqlite3_int64>(now_unix_seconds)) == SQLITE_OK &&
        BindText(statement, 10, adapter_id) &&
        sqlite3_bind_int64(statement, 11, static_cast<sqlite3_int64>(expected_generation)) == SQLITE_OK &&
        BindText(statement, 12, expected_descriptor_sha256) &&
        sqlite3_bind_int(statement, 13, static_cast<int>(replacement.revocation)) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 14, static_cast<sqlite3_int64>(now_unix_seconds)) == SQLITE_OK;
    const bool updated = bound && sqlite3_step(statement) == SQLITE_DONE &&
        sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    if (!updated || !InsertEvent(database_, replacement, "replaced",
            expected_descriptor_sha256, now_unix_seconds))
        return false;
    return transaction.Commit();
}

bool SqliteAdapterTrustStore::SetRevocation(
    const std::string& adapter_id,
    std::uint64_t expected_generation,
    const std::string& expected_descriptor_sha256,
    AdapterRevocationState state,
    const std::string& owner_decision_ref,
    std::uint64_t now_unix_seconds)
{
    if (!ready_ || !ValidText(adapter_id, 128) ||
        expected_generation == 0 ||
        expected_generation >= static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()) ||
        !IsSha256(expected_descriptor_sha256) ||
        !IsDecisionReference(owner_decision_ref) ||
        now_unix_seconds == 0 ||
        (state != AdapterRevocationState::Active &&
         state != AdapterRevocationState::Suspended &&
         state != AdapterRevocationState::Revoked))
        return false;

    const auto next_generation = expected_generation + 1;
    const auto next_trust_reference = adapters::ComputeAdapterTrustReference(
        adapter_id, next_generation, expected_descriptor_sha256);
    if (next_trust_reference.empty())
        return false;

    std::lock_guard lock(mutex_);
    Transaction transaction(database_);
    if (!transaction.Active())
        return false;

    sqlite3_stmt* read = nullptr;
    if (sqlite3_prepare_v2(database_,
        "SELECT revocation,updated_at_unix FROM adapter_trust_records WHERE adapter_id=?1 "
        "AND generation=?2 AND descriptor_sha256=?3",
        -1, &read, nullptr) != SQLITE_OK)
        return false;
    const bool read_bound = BindText(read, 1, adapter_id) &&
        sqlite3_bind_int64(read, 2, static_cast<sqlite3_int64>(expected_generation)) == SQLITE_OK &&
        BindText(read, 3, expected_descriptor_sha256);
    const int read_step = read_bound ? sqlite3_step(read) : SQLITE_ERROR;
    const auto current_state = read_step == SQLITE_ROW
        ? static_cast<AdapterRevocationState>(sqlite3_column_int(read, 0))
        : AdapterRevocationState::Unknown;
    const auto current_updated_at = read_step == SQLITE_ROW
        ? static_cast<std::uint64_t>(sqlite3_column_int64(read, 1)) : 0;
    sqlite3_finalize(read);
    if (read_step != SQLITE_ROW || !ValidRevocationTransition(current_state, state) ||
        now_unix_seconds < current_updated_at)
        return false;

    sqlite3_stmt* update = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE adapter_trust_records SET revocation=?1,generation=?2,"
        "trust_reference=?3,owner_decision_ref=?4,updated_at_unix=?5 "
        "WHERE adapter_id=?6 AND generation=?7 AND descriptor_sha256=?8 "
        "AND updated_at_unix<=?9",
        -1, &update, nullptr) != SQLITE_OK)
        return false;
    const bool bound =
        sqlite3_bind_int(update, 1, static_cast<int>(state)) == SQLITE_OK &&
        sqlite3_bind_int64(update, 2, static_cast<sqlite3_int64>(next_generation)) == SQLITE_OK &&
        BindText(update, 3, next_trust_reference) &&
        BindText(update, 4, owner_decision_ref) &&
        sqlite3_bind_int64(update, 5, static_cast<sqlite3_int64>(now_unix_seconds)) == SQLITE_OK &&
        BindText(update, 6, adapter_id) &&
        sqlite3_bind_int64(update, 7, static_cast<sqlite3_int64>(expected_generation)) == SQLITE_OK &&
        BindText(update, 8, expected_descriptor_sha256) &&
        sqlite3_bind_int64(update, 9, static_cast<sqlite3_int64>(now_unix_seconds)) == SQLITE_OK;
    const bool updated = bound && sqlite3_step(update) == SQLITE_DONE &&
        sqlite3_changes(database_) == 1;
    sqlite3_finalize(update);
    if (!updated)
        return false;

    AdapterTrustRecord event_record;
    event_record.adapter_id = adapter_id;
    event_record.descriptor_sha256 = expected_descriptor_sha256;
    event_record.generation = expected_generation + 1;
    event_record.revocation = state;
    event_record.owner_decision_ref = owner_decision_ref;
    event_record.updated_at_unix_seconds = now_unix_seconds;
    if (!InsertEvent(database_, event_record,
            state == AdapterRevocationState::Active ? "reinstated" :
            state == AdapterRevocationState::Suspended ? "suspended" : "revoked",
            expected_descriptor_sha256, now_unix_seconds))
        return false;
    return transaction.Commit();
}

} // namespace sovereign::adapter_registry
