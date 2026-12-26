#include "sovereign/cognitive_store.hpp"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#endif
namespace sovereign::cognition {
namespace {
constexpr char kGenesisHash[] = "0000000000000000000000000000000000000000000000000000000000000000";
constexpr int kApplicationId = 0x534F5652;
constexpr std::size_t kMaxPayloadBytes = 4U * 1024U * 1024U;
constexpr std::size_t kMaxProvenanceBytes = 64U * 1024U;
constexpr std::size_t kMaxStateBytes = 4U * 1024U * 1024U;
[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }
void check_sqlite(int result, sqlite3* database, std::string_view operation) {
    if (result != SQLITE_OK && result != SQLITE_DONE && result != SQLITE_ROW) {
        const std::string detail = database ? sqlite3_errmsg(database) : sqlite3_errstr(result);
        fail(std::string(operation) + ": " + detail);
    }
}
void execute(sqlite3* database, const char* sql) {
    char* error = nullptr;
    const int result = sqlite3_exec(database, sql, nullptr, nullptr, &error);
    if (result != SQLITE_OK) {
        const std::string detail = error ? error : sqlite3_errmsg(database);
        sqlite3_free(error);
        fail(std::string("SQLite statement failed: ") + detail);
    }
}
class Statement final {
public:
    Statement(sqlite3* database, const char* sql) : database_(database) {
        check_sqlite(sqlite3_prepare_v2(database_, sql, -1, &statement_, nullptr), database_, "prepare");
    }
    ~Statement() { sqlite3_finalize(statement_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    void bind_text(int index, const std::string& value) {
        check_sqlite(sqlite3_bind_text(statement_, index, value.c_str(),
            static_cast<int>(value.size()), SQLITE_TRANSIENT), database_, "bind text");
    }
    void bind_int64(int index, std::int64_t value) {
        check_sqlite(sqlite3_bind_int64(statement_, index, value), database_, "bind integer");
    }
    int step() {
        const int result = sqlite3_step(statement_);
        if (result != SQLITE_ROW && result != SQLITE_DONE) check_sqlite(result, database_, "step");
        return result;
    }
    std::string text(int column) const {
        const auto* value = sqlite3_column_text(statement_, column);
        if (!value) return {};
        const auto byte_count = sqlite3_column_bytes(statement_, column);
        return std::string(reinterpret_cast<const char*>(value), static_cast<std::size_t>(byte_count));
    }
    std::int64_t integer(int column) const { return sqlite3_column_int64(statement_, column); }
private:
    sqlite3* database_{nullptr};
    sqlite3_stmt* statement_{nullptr};
};
class Transaction final {
public:
    explicit Transaction(sqlite3* database) : database_(database) { execute(database_, "BEGIN IMMEDIATE"); }
    ~Transaction() { if (!committed_) sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); }
    void commit() { execute(database_, "COMMIT"); committed_ = true; }
private:
    sqlite3* database_{nullptr};
    bool committed_{false};
};
class ReadSnapshot final {
public:
    explicit ReadSnapshot(sqlite3* database) : database_(database) { execute(database_, "BEGIN"); }
    ~ReadSnapshot() { if (!committed_) sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); }
    void commit() { execute(database_, "COMMIT"); committed_ = true; }
private:
    sqlite3* database_{nullptr};
    bool committed_{false};
};
std::string make_uuid() {
    std::array<unsigned char, 16> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) fail("cryptographic UUID generation failed");
    bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0FU) | 0x40U);
    bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3FU) | 0x80U);
    constexpr char hex[] = "0123456789abcdef";
    std::string result; result.reserve(36);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4U || i == 6U || i == 8U || i == 10U) result.push_back('-');
        result.push_back(hex[(bytes[i] >> 4U) & 0x0FU]); result.push_back(hex[bytes[i] & 0x0FU]);
    }
    return result;
}
std::string sha256(const std::string& value) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1)
        fail("SHA-256 operation failed");
    constexpr char hex[] = "0123456789abcdef";
    std::string result; result.reserve(static_cast<std::size_t>(length) * 2U);
    for (unsigned int i = 0; i < length; ++i) {
        result.push_back(hex[(digest[i] >> 4U) & 0x0FU]); result.push_back(hex[digest[i] & 0x0FU]);
    }
    return result;
}
void add_field(std::string& target, std::string_view value) {
    target += std::to_string(value.size()); target.push_back(':'); target.append(value);
}
std::string event_digest(const EventRecord& event) {
    std::string data;
    add_field(data, std::to_string(event.sequence)); add_field(data, event.event_id);
    add_field(data, std::to_string(static_cast<unsigned int>(event.event_class)));
    add_field(data, event.event_type); add_field(data, event.occurred_at);
    add_field(data, event.source_id); add_field(data, event.trust_label);
    add_field(data, event.provenance_json); add_field(data, event.payload_json);
    add_field(data, event.previous_hash);
    return sha256(data);
}
std::string identity_digest(const SystemIdentity& identity) {
    std::string data;
    add_field(data, identity.system_id);
    add_field(data, std::to_string(identity.schema_version));
    add_field(data, identity.created_at);
    return sha256(data);
}
std::string state_digest(const CognitiveState& state) {
    std::string data;
    add_field(data, std::to_string(state.schema_version));
    add_field(data, std::to_string(state.revision));
    add_field(data, state.document_json);
    add_field(data, state.updated_at);
    return sha256(data);
}
bool valid_json(sqlite3* database, const std::string& json) {
    Statement query(database, "SELECT json_valid(?1)"); query.bind_text(1, json);
    return query.step() == SQLITE_ROW && query.integer(0) == 1;
}
void validate_event(sqlite3* database, const EventInput& event) {
    const auto kind = static_cast<unsigned int>(event.event_class);
    if (kind < 1U || kind > 5U) fail("unknown event class");
    if (event.event_type.empty() || event.event_type.size() > 128U) fail("event_type length invalid");
    if (event.occurred_at.empty() || event.occurred_at.size() > 64U) fail("occurred_at length invalid");
    if (event.source_id.empty() || event.source_id.size() > 256U) fail("source_id length invalid");
    if (event.trust_label.empty() || event.trust_label.size() > 64U) fail("trust_label length invalid");
    if (event.provenance_json.size() > kMaxProvenanceBytes || event.payload_json.size() > kMaxPayloadBytes)
        fail("event data exceeds configured size limit");
    if (!valid_json(database, event.provenance_json)) fail("provenance_json is invalid JSON");
    if (!valid_json(database, event.payload_json)) fail("payload_json is invalid JSON");
}
std::int64_t scalar_integer(sqlite3* database, const char* sql) {
    Statement query(database, sql); if (query.step() != SQLITE_ROW) fail("expected scalar result");
    return query.integer(0);
}
} // namespace
CognitiveStore::CognitiveStore(sqlite3* database) noexcept : database_(database) {}
CognitiveStore::~CognitiveStore() { if (database_) sqlite3_close_v2(database_); }
std::unique_ptr<CognitiveStore> CognitiveStore::Open(const std::filesystem::path& path) {
    if (path.empty()) fail("database path must not be empty");
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code error; std::filesystem::create_directories(parent, error);
        if (error) fail("cannot create state directory: " + error.message());
    }
    std::error_code status_error;
    const auto status = std::filesystem::symlink_status(path, status_error);
    if (!status_error && std::filesystem::exists(status) && std::filesystem::is_symlink(status))
        fail("refusing symbolic-link database path");
    sqlite3* database = nullptr;
    const auto utf8_path = path.u8string();
    const std::string filename(reinterpret_cast<const char*>(utf8_path.data()), utf8_path.size());
    const int opened = sqlite3_open_v2(filename.c_str(), &database,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_NOFOLLOW, nullptr);
    if (opened != SQLITE_OK) {
        const std::string detail = database ? sqlite3_errmsg(database) : "allocation failed";
        if (database) sqlite3_close_v2(database);
        fail("cannot open cognitive store: " + detail);
    }
    check_sqlite(sqlite3_busy_timeout(database, 5000), database, "set bounded SQLite busy timeout");
    auto store = std::unique_ptr<CognitiveStore>(new CognitiveStore(database));
    execute(database, "PRAGMA foreign_keys=ON");
    const auto existing_schema_version = scalar_integer(database, "PRAGMA user_version");
    const auto existing_application_id = scalar_integer(database, "PRAGMA application_id");
    if (existing_schema_version == 0) {
        if (existing_application_id != 0)
            fail("unversioned database has an application_id; refusing implicit initialization");
        const auto existing_tables = scalar_integer(database,
            "SELECT count(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'");
        if (existing_tables != 0)
            fail("unversioned database contains application tables; refusing implicit recovery");
    } else if (existing_schema_version != static_cast<std::int64_t>(kStorageSchemaVersion) ||
               existing_application_id != kApplicationId) {
        fail("database identity or schema version is unsupported; refusing modification");
    }
#if defined(__unix__) || defined(__APPLE__)
    if (::chmod(filename.c_str(), S_IRUSR | S_IWUSR) != 0)
        fail("cannot restrict cognitive database permissions to owner read/write");
#endif
    {
        Statement journal_mode(database, "PRAGMA journal_mode=WAL");
        if (journal_mode.step() != SQLITE_ROW || journal_mode.text(0) != "wal")
            fail("SQLite WAL mode is unavailable; refusing weaker durability");
    }
    execute(database, "PRAGMA synchronous=FULL");
    if (scalar_integer(database, "PRAGMA synchronous") != 2)
        fail("SQLite FULL synchronous durability could not be established");
    execute(database, "PRAGMA trusted_schema=OFF");
    store->initialize_or_validate();
    if (!store->verify_integrity()) fail("cognitive store startup integrity verification failed");
    return store;
}
void CognitiveStore::initialize_or_validate() {
    const auto version = scalar_integer(database_, "PRAGMA user_version");
    if (version == 0) {
        const auto existing_application_id = scalar_integer(database_, "PRAGMA application_id");
        if (existing_application_id != 0)
            fail("unversioned database has an application_id; refusing implicit initialization");
        const auto tables = scalar_integer(database_,
            "SELECT count(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'");
        if (tables != 0) fail("unversioned database contains tables; refusing implicit recovery");
        Transaction transaction(database_);
        execute(database_, R"SQL(
            CREATE TABLE system_identity(singleton INTEGER PRIMARY KEY CHECK(singleton=1),
                system_id TEXT NOT NULL UNIQUE, identity_schema_version INTEGER NOT NULL CHECK(identity_schema_version=1),
                created_at TEXT NOT NULL, integrity_hash TEXT NOT NULL) STRICT;
            CREATE TABLE cognitive_state(singleton INTEGER PRIMARY KEY CHECK(singleton=1),
                state_schema_version INTEGER NOT NULL CHECK(state_schema_version=1),
                revision INTEGER NOT NULL CHECK(revision>=0), document_json TEXT NOT NULL CHECK(json_valid(document_json)),
                updated_at TEXT NOT NULL, integrity_hash TEXT NOT NULL) STRICT;
            CREATE TABLE event_journal(sequence INTEGER PRIMARY KEY, event_id TEXT NOT NULL UNIQUE,
                event_class INTEGER NOT NULL CHECK(event_class BETWEEN 1 AND 5), event_type TEXT NOT NULL,
                occurred_at TEXT NOT NULL, source_id TEXT NOT NULL, trust_label TEXT NOT NULL,
                provenance_json TEXT NOT NULL CHECK(json_valid(provenance_json)),
                payload_json TEXT NOT NULL CHECK(json_valid(payload_json)), previous_hash TEXT NOT NULL,
                event_hash TEXT NOT NULL UNIQUE) STRICT;
            CREATE TABLE journal_head(singleton INTEGER PRIMARY KEY CHECK(singleton=1),
                last_sequence INTEGER NOT NULL CHECK(last_sequence>=0), last_hash TEXT NOT NULL) STRICT;
            CREATE TRIGGER event_journal_no_update BEFORE UPDATE ON event_journal BEGIN
                SELECT RAISE(ABORT,'event journal is append-only'); END;
            CREATE TRIGGER event_journal_no_delete BEFORE DELETE ON event_journal BEGIN
                SELECT RAISE(ABORT,'event journal is append-only'); END;
        )SQL");
        SystemIdentity initial_identity{make_uuid(), kIdentitySchemaVersion, utc_timestamp_now()};
        Statement identity(database_, "INSERT INTO system_identity VALUES(1,?1,?2,?3,?4)");
        identity.bind_text(1, initial_identity.system_id);
        identity.bind_int64(2, static_cast<std::int64_t>(initial_identity.schema_version));
        identity.bind_text(3, initial_identity.created_at);
        identity.bind_text(4, identity_digest(initial_identity)); identity.step();
        CognitiveState initial_state;
        initial_state.updated_at = utc_timestamp_now();
        Statement state(database_, "INSERT INTO cognitive_state VALUES(1,?1,0,'{}',?2,?3)");
        state.bind_int64(1, static_cast<std::int64_t>(initial_state.schema_version));
        state.bind_text(2, initial_state.updated_at);
        state.bind_text(3, state_digest(initial_state)); state.step();
        Statement head(database_, "INSERT INTO journal_head VALUES(1,0,?1)");
        head.bind_text(1, kGenesisHash); head.step();
        execute(database_, "PRAGMA application_id=1397708370"); execute(database_, "PRAGMA user_version=1");
        transaction.commit(); return;
    }
    if (version != static_cast<std::int64_t>(kStorageSchemaVersion))
        fail("unsupported storage schema version; refusing automatic migration");
    if (scalar_integer(database_, "PRAGMA application_id") != kApplicationId)
        fail("database application_id mismatch");
}
SystemIdentity CognitiveStore::identity() const {
    Statement query(database_, "SELECT system_id,identity_schema_version,created_at FROM system_identity WHERE singleton=1");
    if (query.step() != SQLITE_ROW) fail("Sovereign identity record is missing");
    return {query.text(0), static_cast<std::uint32_t>(query.integer(1)), query.text(2)};
}
CognitiveState CognitiveStore::state() const {
    Statement query(database_, "SELECT state_schema_version,revision,document_json,updated_at FROM cognitive_state WHERE singleton=1");
    if (query.step() != SQLITE_ROW) fail("cognitive state record is missing");
    return {static_cast<std::uint32_t>(query.integer(0)), static_cast<std::uint64_t>(query.integer(1)),
        query.text(2), query.text(3)};
}
std::vector<EventRecord> CognitiveStore::events(std::size_t limit) const {
    if (limit == 0U || limit > 10000U) fail("event page limit must be between 1 and 10000");
    Statement query(database_, "SELECT sequence,event_id,event_class,event_type,occurred_at,source_id,trust_label,"
        "provenance_json,payload_json,previous_hash,event_hash FROM event_journal ORDER BY sequence DESC LIMIT ?1");
    query.bind_int64(1, static_cast<std::int64_t>(limit));
    std::vector<EventRecord> result;
    while (query.step() == SQLITE_ROW) {
        EventRecord event;
        event.sequence = static_cast<std::uint64_t>(query.integer(0)); event.event_id = query.text(1);
        event.event_class = static_cast<EventClass>(query.integer(2)); event.event_type = query.text(3);
        event.occurred_at = query.text(4); event.source_id = query.text(5); event.trust_label = query.text(6);
        event.provenance_json = query.text(7); event.payload_json = query.text(8);
        event.previous_hash = query.text(9); event.event_hash = query.text(10);
        result.push_back(std::move(event));
    }
    std::reverse(result.begin(), result.end());
    return result;
}
bool CognitiveStore::verify_integrity() const {
    try {
        ReadSnapshot snapshot(database_);
        verify_integrity_or_throw();
        snapshot.commit();
        return true;
    } catch (...) {
        return false;
    }
}
void CognitiveStore::verify_integrity_or_throw() const {
    const auto append_only_triggers = scalar_integer(database_,
        "SELECT count(*) FROM sqlite_master WHERE type='trigger' "
        "AND name IN ('event_journal_no_update','event_journal_no_delete')");
    if (append_only_triggers != 2) fail("event journal append-only guards are missing");
    Statement check(database_, "PRAGMA quick_check");
    if (check.step() != SQLITE_ROW || check.text(0) != "ok") fail("SQLite quick_check failed");
    const auto who = identity();
    if (who.system_id.empty() || who.schema_version != kIdentitySchemaVersion || who.created_at.empty())
        fail("Sovereign identity record invalid");
    Statement identity_hash(database_, "SELECT integrity_hash FROM system_identity WHERE singleton=1");
    if (identity_hash.step() != SQLITE_ROW || identity_hash.text(0) != identity_digest(who))
        fail("Sovereign identity integrity check failed");
    const auto current = state();
    if (current.schema_version != kCognitiveStateSchemaVersion || !valid_json(database_, current.document_json))
        fail("cognitive state schema or JSON validation failed");
    Statement state_hash(database_, "SELECT integrity_hash FROM cognitive_state WHERE singleton=1");
    if (state_hash.step() != SQLITE_ROW || state_hash.text(0) != state_digest(current))
        fail("cognitive state integrity check failed");
    const auto state_event_count = scalar_integer(database_,
        "SELECT count(*) FROM event_journal WHERE event_type='cognitive.state.updated'");
    if (state_event_count < 0 || static_cast<std::uint64_t>(state_event_count) != current.revision)
        fail("cognitive state revision does not match its durable history");
    if (current.revision > 0U) {
        Statement latest_state_event(database_,
            "SELECT occurred_at,payload_json FROM event_journal "
            "WHERE event_type='cognitive.state.updated' ORDER BY sequence DESC LIMIT 1");
        if (latest_state_event.step() != SQLITE_ROW ||
            latest_state_event.text(0) != current.updated_at ||
            latest_state_event.text(1) != current.document_json)
            fail("current cognitive state does not match its latest history event");
    }
    std::string previous = kGenesisHash;
    std::uint64_t expected_sequence = 1U;
    Statement journal(database_, "SELECT sequence,event_id,event_class,event_type,occurred_at,source_id,"
        "trust_label,provenance_json,payload_json,previous_hash,event_hash "
        "FROM event_journal ORDER BY sequence ASC");
    while (journal.step() == SQLITE_ROW) {
        EventRecord event;
        event.sequence = static_cast<std::uint64_t>(journal.integer(0));
        event.event_id = journal.text(1);
        event.event_class = static_cast<EventClass>(journal.integer(2));
        event.event_type = journal.text(3);
        event.occurred_at = journal.text(4);
        event.source_id = journal.text(5);
        event.trust_label = journal.text(6);
        event.provenance_json = journal.text(7);
        event.payload_json = journal.text(8);
        event.previous_hash = journal.text(9);
        event.event_hash = journal.text(10);
        if (event.sequence != expected_sequence) fail("event journal sequence gap");
        if (event.previous_hash != previous) fail("event predecessor hash mismatch");
        if (event.event_hash != event_digest(event)) fail("event journal hash mismatch");
        const auto kind = static_cast<unsigned int>(event.event_class);
        if (kind < 1U || kind > 5U) fail("unknown event class in journal");
        if (!valid_json(database_, event.provenance_json) || !valid_json(database_, event.payload_json))
            fail("event journal JSON validation failed");
        previous = event.event_hash;
        ++expected_sequence;
    }
    Statement head(database_, "SELECT last_sequence,last_hash FROM journal_head WHERE singleton=1");
    if (head.step() != SQLITE_ROW) fail("journal head missing");
    if (static_cast<std::uint64_t>(head.integer(0)) != expected_sequence - 1U ||
        head.text(1) != previous) fail("journal head mismatch or truncation detected");
}
EventRecord CognitiveStore::append_event_in_transaction(const EventInput& input) {
    validate_event(database_, input);
    Statement head(database_, "SELECT last_sequence,last_hash FROM journal_head WHERE singleton=1");
    if (head.step() != SQLITE_ROW) fail("journal head missing");
    const auto previous_sequence = head.integer(0);
    if (previous_sequence == std::numeric_limits<std::int64_t>::max()) fail("journal sequence exhausted");
    EventRecord record; static_cast<EventInput&>(record) = input;
    record.sequence = static_cast<std::uint64_t>(previous_sequence + 1);
    record.event_id = make_uuid(); record.previous_hash = head.text(1); record.event_hash = event_digest(record);
    Statement insert(database_, "INSERT INTO event_journal(sequence,event_id,event_class,event_type,occurred_at,"
        "source_id,trust_label,provenance_json,payload_json,previous_hash,event_hash) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11)");
    insert.bind_int64(1, previous_sequence + 1); insert.bind_text(2, record.event_id);
    insert.bind_int64(3, static_cast<std::int64_t>(record.event_class)); insert.bind_text(4, record.event_type);
    insert.bind_text(5, record.occurred_at); insert.bind_text(6, record.source_id);
    insert.bind_text(7, record.trust_label); insert.bind_text(8, record.provenance_json);
    insert.bind_text(9, record.payload_json); insert.bind_text(10, record.previous_hash);
    insert.bind_text(11, record.event_hash); insert.step();
    Statement update(database_, "UPDATE journal_head SET last_sequence=?1,last_hash=?2 WHERE singleton=1");
    update.bind_int64(1, previous_sequence + 1); update.bind_text(2, record.event_hash); update.step();
    return record;
}
void CognitiveStore::append_event(const EventInput& event) {
    if (event.event_type == "cognitive.state.updated")
        fail("cognitive.state.updated is reserved for atomic internal state transitions");
    Transaction transaction(database_);
    static_cast<void>(append_event_in_transaction(event));
    transaction.commit();
}
CognitiveState CognitiveStore::update_state(std::uint64_t expected_revision,
    const std::string& document_json, const std::string& updated_at) {
    if (document_json.size() > kMaxStateBytes) fail("cognitive state size limit exceeded");
    if (updated_at.empty() || updated_at.size() > 64U) fail("updated_at length invalid");
    if (!valid_json(database_, document_json)) fail("cognitive state is invalid JSON");
    if (expected_revision >= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        fail("cognitive state revision exhausted");
    Transaction transaction(database_);
    CognitiveState next_state{kCognitiveStateSchemaVersion, expected_revision + 1U,
        document_json, updated_at};
    Statement update(database_, "UPDATE cognitive_state SET revision=?1,document_json=?2,updated_at=?3,"
        "integrity_hash=?4 WHERE singleton=1 AND revision=?5");
    update.bind_int64(1, static_cast<std::int64_t>(next_state.revision));
    update.bind_text(2, next_state.document_json); update.bind_text(3, next_state.updated_at);
    update.bind_text(4, state_digest(next_state));
    update.bind_int64(5, static_cast<std::int64_t>(expected_revision)); update.step();
    if (sqlite3_changes(database_) != 1) fail("cognitive state revision conflict");
    EventInput event;
    event.event_class = EventClass::StateTransition; event.event_type = "cognitive.state.updated";
    event.occurred_at = updated_at; event.source_id = "sovereign.cognitive_substrate";
    event.trust_label = "internal";
    event.provenance_json = R"({"kind":"internal","component":"cognitive_store","schema_version":1})";
    event.payload_json = document_json;
    static_cast<void>(append_event_in_transaction(event));
    transaction.commit(); return state();
}
std::string utc_timestamp_now() {
    const auto now = std::chrono::system_clock::now();
    const auto value = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &value);
#else
    gmtime_r(&value, &utc);
#endif
    std::ostringstream output; output << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return output.str();
}
} // namespace sovereign::cognition
