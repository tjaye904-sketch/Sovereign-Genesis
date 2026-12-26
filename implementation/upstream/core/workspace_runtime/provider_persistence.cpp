#include "provider_persistence.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <system_error>
#include <filesystem>
#include <limits>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

#include <sqlite3.h>

namespace sovereign::workspace_runtime
{
namespace
{

constexpr int kSchemaVersion = 3;

bool ValidText(const std::string& value, std::size_t maximum)
{
    return !value.empty() && value.size() <= maximum && value.find('\0') == std::string::npos;
}

bool IsLowerHex(const std::string& value, std::size_t expected_size)
{
    return value.size() == expected_size &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        });
}

bool Exec(sqlite3* database, const char* sql)
{
    return sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

class Transaction
{
public:
    explicit Transaction(sqlite3* database) : database_(database), active_(Exec(database, "BEGIN IMMEDIATE")) {}
    ~Transaction()
    {
        if (active_)
            (void)Exec(database_, "ROLLBACK");
    }
    [[nodiscard]] bool Active() const noexcept { return active_; }
    [[nodiscard]] bool Commit()
    {
        if (!active_ || !Exec(database_, "COMMIT"))
            return false;
        active_ = false;
        return true;
    }

private:
    sqlite3* database_;
    bool active_;
};

void AppendDescriptorU32(std::string& out, std::uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<char>((value >> shift) & 0xffU));
}

void AppendDescriptorString(std::string& out, const std::string& value)
{
    AppendDescriptorU32(out, static_cast<std::uint32_t>(value.size()));
    out.append(value);
}

bool ReadDescriptorU32(const std::string& data, std::size_t& offset, std::uint32_t& value)
{
    if (data.size() - offset < 4)
        return false;
    value = 0;
    for (int i = 0; i < 4; ++i)
        value = (value << 8) | static_cast<unsigned char>(data[offset++]);
    return true;
}

bool ReadDescriptorString(
    const std::string& data,
    std::size_t& offset,
    std::size_t maximum,
    std::string& value)
{
    std::uint32_t size = 0;
    if (!ReadDescriptorU32(data, offset, size) || size == 0 || size > maximum ||
        data.size() - offset < size)
        return false;
    value.assign(data.data() + offset, size);
    offset += size;
    return value.find('\0') == std::string::npos;
}

std::string SerializeProviderDescriptor(const ProviderDescriptor& descriptor)
{
    if (ProviderDescriptorDigest(descriptor).empty())
        return {};
    std::string data;
    AppendDescriptorString(data, descriptor.provider_version);
    AppendDescriptorU32(data, descriptor.protocol_version);
    AppendDescriptorU32(data, static_cast<std::uint32_t>(descriptor.supported_substrates.size()));
    for (const auto& substrate : descriptor.supported_substrates)
        AppendDescriptorString(data, substrate);
    AppendDescriptorU32(data, static_cast<std::uint32_t>(descriptor.supported_operations.size()));
    for (const auto operation : descriptor.supported_operations)
        AppendDescriptorU32(data, static_cast<std::uint32_t>(operation));
    data.push_back(static_cast<char>(descriptor.test_only ? 1 : 0));
    return data;
}

bool DeserializeProviderDescriptor(
    const std::string& provider_id,
    const std::string& data,
    ProviderDescriptor& descriptor)
{
    if (!ValidText(provider_id, 128) || data.empty())
        return false;
    ProviderDescriptor parsed;
    parsed.provider_id = provider_id;
    std::size_t offset = 0;
    if (!ReadDescriptorString(data, offset, 64, parsed.provider_version) ||
        !ReadDescriptorU32(data, offset, parsed.protocol_version))
        return false;
    std::uint32_t substrate_count = 0;
    if (!ReadDescriptorU32(data, offset, substrate_count) || substrate_count == 0 || substrate_count > 16)
        return false;
    for (std::uint32_t i = 0; i < substrate_count; ++i)
    {
        std::string substrate;
        if (!ReadDescriptorString(data, offset, 32, substrate))
            return false;
        parsed.supported_substrates.push_back(std::move(substrate));
    }
    std::uint32_t operation_count = 0;
    if (!ReadDescriptorU32(data, offset, operation_count) || operation_count == 0 || operation_count > 16)
        return false;
    for (std::uint32_t i = 0; i < operation_count; ++i)
    {
        std::uint32_t operation = 0;
        if (!ReadDescriptorU32(data, offset, operation) ||
            operation == static_cast<std::uint32_t>(RuntimeOperation::Invalid) ||
            operation > static_cast<std::uint32_t>(RuntimeOperation::Destroy))
            return false;
        parsed.supported_operations.push_back(static_cast<RuntimeOperation>(operation));
    }
    if (data.size() - offset != 1)
        return false;
    const auto test_only = static_cast<unsigned char>(data[offset]);
    if (test_only > 1)
        return false;
    parsed.test_only = test_only == 1;
    if (ProviderDescriptorDigest(parsed).empty())
        return false;
    descriptor = std::move(parsed);
    return true;
}

bool ConfigureDatabase(sqlite3* database)
{
    if (database == nullptr)
        return false;
    sqlite3_busy_timeout(database, 5000);
    sqlite3_extended_result_codes(database, 1);
    (void)sqlite3_db_config(database, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr);
    if (!Exec(database,
            "PRAGMA journal_mode=DELETE;"
            "PRAGMA synchronous=FULL;"
            "PRAGMA secure_delete=ON;"
            "PRAGMA trusted_schema=OFF;"
            "PRAGMA foreign_keys=ON;"
            "PRAGMA temp_store=MEMORY;"))
        return false;

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database, "PRAGMA quick_check(1)", -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool check_row = sqlite3_step(statement) == SQLITE_ROW;
    const auto* check_text = check_row ? sqlite3_column_text(statement, 0) : nullptr;
    const bool healthy = check_text != nullptr &&
        std::string_view(reinterpret_cast<const char*>(check_text)) == "ok";
    sqlite3_finalize(statement);
    if (!healthy)
        return false;

    if (sqlite3_prepare_v2(database, "PRAGMA user_version", -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool version_read = sqlite3_step(statement) == SQLITE_ROW;
    int version = version_read ? sqlite3_column_int(statement, 0) : -1;
    sqlite3_finalize(statement);
    if (!version_read || version > kSchemaVersion || version < 0)
        return false;

    if (version == 0)
    {
        Transaction transaction(database);
        if (!transaction.Active() || !Exec(database,
            "CREATE TABLE IF NOT EXISTS provider_keys ("
            " provider_id TEXT NOT NULL, key_id TEXT NOT NULL,"
            " public_key BLOB NOT NULL CHECK(length(public_key)=32),"
            " revoked_at INTEGER, PRIMARY KEY(provider_id,key_id));"
            "CREATE TABLE IF NOT EXISTS provider_receipt_replays ("
            " provider_id TEXT NOT NULL, session_id TEXT NOT NULL,"
            " core_nonce TEXT NOT NULL, request_id TEXT NOT NULL,"
            " idempotency_key TEXT NOT NULL, provider_sequence INTEGER NOT NULL CHECK(provider_sequence>0),"
            " PRIMARY KEY(provider_id,session_id,core_nonce),"
            " UNIQUE(provider_id,session_id,request_id),"
            " UNIQUE(provider_id,session_id,idempotency_key));"
            "CREATE TABLE IF NOT EXISTS provider_session_sequences ("
            " provider_id TEXT NOT NULL, session_id TEXT NOT NULL,"
            " last_sequence INTEGER NOT NULL CHECK(last_sequence>=0),"
            " PRIMARY KEY(provider_id,session_id));"
            "PRAGMA user_version=1;") || !transaction.Commit())
            return false;
        version = 1;
    }
    if (version == 1)
    {
        Transaction transaction(database);
        if (!transaction.Active() || !Exec(database,
            "CREATE TABLE IF NOT EXISTS provider_descriptors ("
            " provider_id TEXT PRIMARY KEY, descriptor_blob BLOB NOT NULL,"
            " descriptor_digest TEXT NOT NULL, pinned_at_unix INTEGER NOT NULL,"
            " generation INTEGER NOT NULL CHECK(generation>0),"
            " active INTEGER NOT NULL CHECK(active IN(0,1)),"
            " revoked_at_unix INTEGER NOT NULL DEFAULT 0);"
            "PRAGMA user_version=2;") || !transaction.Commit())
            return false;
        version = 2;
    }
    if (version == 2)
    {
        Transaction transaction(database);
        if (!transaction.Active() || !Exec(database,
            "CREATE TABLE IF NOT EXISTS provider_sessions ("
            " session_id TEXT PRIMARY KEY, provider_id TEXT NOT NULL,"
            " provider_version TEXT NOT NULL, core_host_id TEXT NOT NULL, signing_key_id TEXT NOT NULL,"
            " session_nonce_digest TEXT NOT NULL, issued_at_unix INTEGER NOT NULL,"
            " expires_at_unix INTEGER NOT NULL, revoked_at_unix INTEGER NOT NULL DEFAULT 0,"
            " CHECK(expires_at_unix>issued_at_unix));"
            "CREATE INDEX IF NOT EXISTS provider_sessions_provider_idx "
            "ON provider_sessions(provider_id,expires_at_unix);"
            "PRAGMA user_version=3;") || !transaction.Commit())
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
    const auto parent = database_path.parent_path().empty() ?
        std::filesystem::current_path(filesystem_error) : database_path.parent_path();
    if (filesystem_error)
        return nullptr;
    std::filesystem::create_directories(parent, filesystem_error);
    if (filesystem_error)
        return nullptr;
    struct stat parent_metadata {};
    if (lstat(parent.c_str(), &parent_metadata) != 0 || !S_ISDIR(parent_metadata.st_mode) ||
        S_ISLNK(parent_metadata.st_mode) || parent_metadata.st_uid != geteuid() ||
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
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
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
    if (lstat(path.c_str(), &after) != 0 || !S_ISREG(after.st_mode) ||
        after.st_uid != geteuid() || (after.st_mode & 0077) != 0 ||
        (before.st_ino != 0 && (before.st_ino != after.st_ino || before.st_dev != after.st_dev)) ||
        !ConfigureDatabase(database))
    {
        sqlite3_close(database);
        return nullptr;
    }
    return database;
}

bool BindText(sqlite3_stmt* statement, int index, const std::string& value)
{
    return sqlite3_bind_text(statement, index, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT) == SQLITE_OK;
}

bool KeyRowMatches(sqlite3* database, const ProviderPublicKey& key, bool& exists, bool& revoked)
{
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database,
        "SELECT public_key, revoked_at FROM provider_keys WHERE provider_id=?1 AND key_id=?2",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound = BindText(statement, 1, key.provider_id) && BindText(statement, 2, key.key_id);
    const int step = bound ? sqlite3_step(statement) : SQLITE_ERROR;
    exists = step == SQLITE_ROW;
    revoked = exists && sqlite3_column_type(statement, 1) != SQLITE_NULL;
    const auto* bytes = exists ? static_cast<const std::uint8_t*>(sqlite3_column_blob(statement, 0)) : nullptr;
    const int size = exists ? sqlite3_column_bytes(statement, 0) : 0;
    const bool matches = !exists || (size == static_cast<int>(key.ed25519_public_key.size()) &&
        bytes != nullptr && std::equal(key.ed25519_public_key.begin(), key.ed25519_public_key.end(), bytes));
    sqlite3_finalize(statement);
    return (step == SQLITE_ROW || step == SQLITE_DONE) && matches;
}

} // namespace

SqliteProviderTrustStore::SqliteProviderTrustStore(const std::string& database_path)
    : database_(OpenDatabase(database_path))
{
    ready_ = database_ != nullptr;
}

SqliteProviderTrustStore::~SqliteProviderTrustStore()
{
    if (database_ != nullptr)
        sqlite3_close(database_);
}

bool SqliteProviderTrustStore::Ready() const noexcept
{
    return ready_;
}

bool SqliteProviderTrustStore::TrustKey(const ProviderPublicKey& key)
{
    if (!ready_ || !ValidText(key.provider_id, 128) || !ValidText(key.key_id, 128))
        return false;
    std::lock_guard lock(mutex_);
    Transaction transaction(database_);
    if (!transaction.Active())
        return false;
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "INSERT OR IGNORE INTO provider_keys(provider_id,key_id,public_key,revoked_at) VALUES(?1,?2,?3,NULL)",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound = BindText(statement, 1, key.provider_id) && BindText(statement, 2, key.key_id) &&
        sqlite3_bind_blob(statement, 3, key.ed25519_public_key.data(),
            static_cast<int>(key.ed25519_public_key.size()), SQLITE_TRANSIENT) == SQLITE_OK;
    const bool inserted = bound && sqlite3_step(statement) == SQLITE_DONE &&
        sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    bool exists = false;
    bool revoked = false;
    const bool matches = inserted && KeyRowMatches(database_, key, exists, revoked) && exists && !revoked;
    return matches && transaction.Commit();
}

bool SqliteProviderTrustStore::RotateKey(
    const std::string& provider_id,
    const std::string& old_key_id,
    const ProviderPublicKey& replacement,
    std::uint64_t rotated_at_unix)
{
    if (!ready_ || !ValidText(provider_id, 128) || !ValidText(old_key_id, 128) ||
        replacement.provider_id != provider_id || !ValidText(replacement.key_id, 128) ||
        replacement.key_id == old_key_id || rotated_at_unix == 0 ||
        rotated_at_unix > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()))
        return false;
    std::lock_guard lock(mutex_);
    Transaction transaction(database_);
    if (!transaction.Active())
        return false;
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "INSERT OR IGNORE INTO provider_keys(provider_id,key_id,public_key,revoked_at) VALUES(?1,?2,?3,NULL)",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound = BindText(statement, 1, replacement.provider_id) &&
        BindText(statement, 2, replacement.key_id) &&
        sqlite3_bind_blob(statement, 3, replacement.ed25519_public_key.data(),
            static_cast<int>(replacement.ed25519_public_key.size()), SQLITE_TRANSIENT) == SQLITE_OK;
    const bool inserted = bound && sqlite3_step(statement) == SQLITE_DONE;
    sqlite3_finalize(statement);
    bool exists = false;
    bool revoked = false;
    if (!inserted || !KeyRowMatches(database_, replacement, exists, revoked) || !exists || revoked)
        return false;
    if (sqlite3_prepare_v2(database_,
        "UPDATE provider_keys SET revoked_at=?3 WHERE provider_id=?1 AND key_id=?2 AND revoked_at IS NULL",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool update_bound = BindText(statement, 1, provider_id) && BindText(statement, 2, old_key_id) &&
        sqlite3_bind_int64(statement, 3, static_cast<sqlite3_int64>(rotated_at_unix)) == SQLITE_OK;
    const bool updated = update_bound && sqlite3_step(statement) == SQLITE_DONE &&
        sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    return updated && transaction.Commit();
}

bool SqliteProviderTrustStore::RevokeKey(
    const std::string& provider_id,
    const std::string& key_id,
    std::uint64_t revoked_at_unix)
{
    if (!ready_ || !ValidText(provider_id, 128) || !ValidText(key_id, 128) || revoked_at_unix == 0 ||
        revoked_at_unix > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()))
        return false;
    std::lock_guard lock(mutex_);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE provider_keys SET revoked_at=?3 WHERE provider_id=?1 AND key_id=?2 AND revoked_at IS NULL",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound = BindText(statement, 1, provider_id) && BindText(statement, 2, key_id) &&
        sqlite3_bind_int64(statement, 3, static_cast<sqlite3_int64>(revoked_at_unix)) == SQLITE_OK;
    const bool updated = bound && sqlite3_step(statement) == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    return updated;
}

bool SqliteProviderTrustStore::PinDescriptor(
    const ProviderDescriptor& descriptor,
    std::uint64_t pinned_at_unix)
{
    if (!ready_ || pinned_at_unix == 0 ||
        pinned_at_unix > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()))
        return false;
    const auto digest = ProviderDescriptorDigest(descriptor);
    const auto blob = SerializeProviderDescriptor(descriptor);
    if (digest.empty() || blob.empty())
        return false;
    std::lock_guard lock(mutex_);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "INSERT INTO provider_descriptors(provider_id,descriptor_blob,descriptor_digest,"
        "pinned_at_unix,generation,active,revoked_at_unix) VALUES(?,?,?,?,1,1,0) "
        "ON CONFLICT(provider_id) DO UPDATE SET descriptor_blob=excluded.descriptor_blob,"
        "descriptor_digest=excluded.descriptor_digest,pinned_at_unix=excluded.pinned_at_unix,"
        "generation=provider_descriptors.generation+1,active=1,revoked_at_unix=0 "
        "WHERE provider_descriptors.active=0",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound =
        sqlite3_bind_text(statement, 1, descriptor.provider_id.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_blob(statement, 2, blob.data(), static_cast<int>(blob.size()), SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 3, digest.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 4, static_cast<sqlite3_int64>(pinned_at_unix)) == SQLITE_OK;
    const bool inserted = bound && sqlite3_step(statement) == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    return inserted;
}

bool SqliteProviderTrustStore::ReplaceDescriptor(
    const std::string& provider_id,
    const std::string& expected_current_digest,
    const ProviderDescriptor& replacement,
    std::uint64_t replaced_at_unix)
{
    if (!ready_ || !ValidText(provider_id, 128) || replacement.provider_id != provider_id ||
        !ValidText(expected_current_digest, 71) || replaced_at_unix == 0 ||
        replaced_at_unix > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()))
        return false;
    const auto digest = ProviderDescriptorDigest(replacement);
    const auto blob = SerializeProviderDescriptor(replacement);
    if (digest.empty() || blob.empty())
        return false;
    std::lock_guard lock(mutex_);
    Transaction transaction(database_);
    if (!transaction.Active())
        return false;
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE provider_descriptors SET descriptor_blob=?,descriptor_digest=?,"
        "pinned_at_unix=?,generation=generation+1 WHERE provider_id=? "
        "AND descriptor_digest=? AND active=1",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound =
        sqlite3_bind_blob(statement, 1, blob.data(), static_cast<int>(blob.size()), SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 2, digest.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 3, static_cast<sqlite3_int64>(replaced_at_unix)) == SQLITE_OK &&
        sqlite3_bind_text(statement, 4, provider_id.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 5, expected_current_digest.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK;
    const bool updated = bound && sqlite3_step(statement) == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    return updated && transaction.Commit();
}

bool SqliteProviderTrustStore::RevokeDescriptor(
    const std::string& provider_id,
    const std::string& expected_current_digest,
    std::uint64_t revoked_at_unix)
{
    if (!ready_ || !ValidText(provider_id, 128) || !ValidText(expected_current_digest, 71) ||
        revoked_at_unix == 0 ||
        revoked_at_unix > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()))
        return false;
    std::lock_guard lock(mutex_);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE provider_descriptors SET active=0,revoked_at_unix=? "
        "WHERE provider_id=? AND descriptor_digest=? AND active=1",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound =
        sqlite3_bind_int64(statement, 1, static_cast<sqlite3_int64>(revoked_at_unix)) == SQLITE_OK &&
        sqlite3_bind_text(statement, 2, provider_id.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 3, expected_current_digest.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK;
    const bool revoked = bound && sqlite3_step(statement) == SQLITE_DONE && sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    return revoked;
}

bool SqliteProviderTrustStore::ResolveDescriptor(
    const std::string& provider_id,
    ProviderDescriptor& descriptor,
    std::string& descriptor_digest) const
{
    if (!ready_ || !ValidText(provider_id, 128))
        return false;
    std::lock_guard lock(mutex_);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "SELECT descriptor_blob,descriptor_digest FROM provider_descriptors "
        "WHERE provider_id=? AND active=1",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    if (sqlite3_bind_text(statement, 1, provider_id.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK)
    {
        sqlite3_finalize(statement);
        return false;
    }
    const bool row = sqlite3_step(statement) == SQLITE_ROW;
    ProviderDescriptor parsed;
    std::string digest;
    bool valid = false;
    if (row)
    {
        const auto* blob_data = static_cast<const char*>(sqlite3_column_blob(statement, 0));
        const int blob_size = sqlite3_column_bytes(statement, 0);
        const auto* digest_data = reinterpret_cast<const char*>(sqlite3_column_text(statement, 1));
        const int digest_size = sqlite3_column_bytes(statement, 1);
        if (blob_data != nullptr && blob_size > 0 && blob_size <= 4096 &&
            digest_data != nullptr && digest_size == 71)
        {
            const std::string blob(blob_data, static_cast<std::size_t>(blob_size));
            digest.assign(digest_data, static_cast<std::size_t>(digest_size));
            valid = DeserializeProviderDescriptor(provider_id, blob, parsed) &&
                ProviderDescriptorDigest(parsed) == digest;
        }
    }
    sqlite3_finalize(statement);
    if (!valid)
        return false;
    descriptor = std::move(parsed);
    descriptor_digest = std::move(digest);
    return true;
}

bool SqliteProviderTrustStore::RegisterSession(const ProviderSession& session)
{
    if (!ready_ || !ValidText(session.provider_id, 128) ||
        !ValidText(session.provider_version, 64) ||
        !IsLowerHex(session.core_host_id, 32) || !IsLowerHex(session.session_id, 32) ||
        !ValidText(session.signing_key_id, 128) || session.issued_at_unix == 0 ||
        session.expires_at_unix <= session.issued_at_unix ||
        session.expires_at_unix > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()) ||
        session.issued_at_unix > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()))
        return false;
    const auto nonce_digest = ProviderSessionNonceDigest(session);
    if (nonce_digest.empty())
        return false;
    std::lock_guard lock(mutex_);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "INSERT INTO provider_sessions(session_id,provider_id,provider_version,core_host_id,signing_key_id,"
        "session_nonce_digest,issued_at_unix,expires_at_unix,revoked_at_unix)"
        " VALUES(?,?,?,?,?,?,?,?,0)",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound =
        sqlite3_bind_text(statement, 1, session.session_id.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 2, session.provider_id.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 3, session.provider_version.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 4, session.core_host_id.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 5, session.signing_key_id.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 6, nonce_digest.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 7, static_cast<sqlite3_int64>(session.issued_at_unix)) == SQLITE_OK &&
        sqlite3_bind_int64(statement, 8, static_cast<sqlite3_int64>(session.expires_at_unix)) == SQLITE_OK;
    const bool inserted = bound && sqlite3_step(statement) == SQLITE_DONE &&
        sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    return inserted;
}

bool SqliteProviderTrustStore::ResolveSession(
    const std::string& session_id,
    ProviderSessionRecord& session_record) const
{
    if (!ready_ || !IsLowerHex(session_id, 32))
        return false;
    std::lock_guard lock(mutex_);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "SELECT provider_id,provider_version,core_host_id,signing_key_id,session_nonce_digest,"
        "issued_at_unix,expires_at_unix,revoked_at_unix "
        "FROM provider_sessions WHERE session_id=?",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    if (sqlite3_bind_text(statement, 1, session_id.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK)
    {
        sqlite3_finalize(statement);
        return false;
    }
    const bool row = sqlite3_step(statement) == SQLITE_ROW;
    ProviderSessionRecord parsed;
    bool valid = false;
    if (row)
    {
        const auto read_text = [&](int column, std::size_t maximum, std::string& value) {
            const auto* data = reinterpret_cast<const char*>(sqlite3_column_text(statement, column));
            const int size = sqlite3_column_bytes(statement, column);
            if (data == nullptr || size <= 0 || static_cast<std::size_t>(size) > maximum)
                return false;
            value.assign(data, static_cast<std::size_t>(size));
            return ValidText(value, maximum);
        };
        const int digest_size = sqlite3_column_bytes(statement, 4);
        valid = read_text(0, 128, parsed.provider_id) &&
            read_text(1, 64, parsed.provider_version) &&
            read_text(2, 128, parsed.core_host_id) &&
            read_text(3, 128, parsed.signing_key_id) &&
            digest_size == 71 &&
            read_text(4, 71, parsed.session_nonce_digest);
        if (valid)
        {
            parsed.session_id = session_id;
            parsed.issued_at_unix = static_cast<std::uint64_t>(sqlite3_column_int64(statement, 5));
            parsed.expires_at_unix = static_cast<std::uint64_t>(sqlite3_column_int64(statement, 6));
            parsed.revoked_at_unix = static_cast<std::uint64_t>(sqlite3_column_int64(statement, 7));
            valid = IsLowerHex(parsed.core_host_id, 32) &&
                parsed.issued_at_unix > 0 && parsed.expires_at_unix > parsed.issued_at_unix;
        }
    }
    sqlite3_finalize(statement);
    if (!valid)
        return false;
    session_record = std::move(parsed);
    return true;
}

bool SqliteProviderTrustStore::RevokeSession(
    const std::string& provider_id,
    const std::string& session_id,
    std::uint64_t revoked_at_unix)
{
    if (!ready_ || !ValidText(provider_id, 128) || !ValidText(session_id, 128) ||
        revoked_at_unix == 0 ||
        revoked_at_unix > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()))
        return false;
    std::lock_guard lock(mutex_);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "UPDATE provider_sessions SET revoked_at_unix=? "
        "WHERE provider_id=? AND session_id=? AND revoked_at_unix=0",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound =
        sqlite3_bind_int64(statement, 1, static_cast<sqlite3_int64>(revoked_at_unix)) == SQLITE_OK &&
        sqlite3_bind_text(statement, 2, provider_id.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(statement, 3, session_id.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK;
    const bool revoked = bound && sqlite3_step(statement) == SQLITE_DONE &&
        sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    return revoked;
}

bool SqliteProviderTrustStore::Resolve(
    const std::string& provider_id,
    const std::string& key_id,
    ProviderPublicKey& result) const
{
    if (!ready_ || !ValidText(provider_id, 128) || !ValidText(key_id, 128))
        return false;
    std::lock_guard lock(mutex_);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "SELECT public_key FROM provider_keys WHERE provider_id=?1 AND key_id=?2 AND revoked_at IS NULL",
        -1, &statement, nullptr) != SQLITE_OK)
        return false;
    const bool bound = BindText(statement, 1, provider_id) && BindText(statement, 2, key_id);
    const int step = bound ? sqlite3_step(statement) : SQLITE_ERROR;
    const auto* bytes = step == SQLITE_ROW ?
        static_cast<const std::uint8_t*>(sqlite3_column_blob(statement, 0)) : nullptr;
    const int size = step == SQLITE_ROW ? sqlite3_column_bytes(statement, 0) : 0;
    const bool valid = step == SQLITE_ROW && bytes != nullptr &&
        size == static_cast<int>(result.ed25519_public_key.size());
    if (valid)
    {
        result.provider_id = provider_id;
        result.key_id = key_id;
        std::copy(bytes, bytes + size, result.ed25519_public_key.begin());
    }
    sqlite3_finalize(statement);
    return valid;
}

bool SqliteProviderTrustStore::Durable() const noexcept
{
    return ready_;
}

SqliteProviderReceiptReplayGuard::SqliteProviderReceiptReplayGuard(const std::string& database_path)
    : database_(OpenDatabase(database_path))
{
    ready_ = database_ != nullptr;
}

SqliteProviderReceiptReplayGuard::~SqliteProviderReceiptReplayGuard()
{
    if (database_ != nullptr)
        sqlite3_close(database_);
}

bool SqliteProviderReceiptReplayGuard::Ready() const noexcept
{
    return ready_;
}

RuntimeProviderError SqliteProviderReceiptReplayGuard::Accept(const ProviderReceipt& receipt)
{
    if (!ready_ || !ValidText(receipt.provider_id, 128) ||
        !ValidText(receipt.provider_session_id, 128) || !ValidText(receipt.core_nonce, 256) ||
        !ValidText(receipt.request_id, 128) || !ValidText(receipt.idempotency_key, 128) ||
        receipt.provider_sequence == 0 ||
        receipt.provider_sequence > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()))
        return RuntimeProviderError::InvalidRequest;

    std::lock_guard lock(mutex_);
    Transaction transaction(database_);
    if (!transaction.Active())
        return RuntimeProviderError::Unavailable;

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_,
        "SELECT 1 FROM provider_receipt_replays WHERE provider_id=?1 AND session_id=?2 AND "
        "(core_nonce=?3 OR request_id=?4 OR idempotency_key=?5)",
        -1, &statement, nullptr) != SQLITE_OK)
        return RuntimeProviderError::Unavailable;
    const bool bound = BindText(statement, 1, receipt.provider_id) &&
        BindText(statement, 2, receipt.provider_session_id) && BindText(statement, 3, receipt.core_nonce) &&
        BindText(statement, 4, receipt.request_id) && BindText(statement, 5, receipt.idempotency_key);
    const int duplicate_step = bound ? sqlite3_step(statement) : SQLITE_ERROR;
    sqlite3_finalize(statement);
    if (duplicate_step == SQLITE_ROW)
        return RuntimeProviderError::ReplayDetected;
    if (duplicate_step != SQLITE_DONE)
        return RuntimeProviderError::Unavailable;

    if (sqlite3_prepare_v2(database_,
        "SELECT last_sequence FROM provider_session_sequences WHERE provider_id=?1 AND session_id=?2",
        -1, &statement, nullptr) != SQLITE_OK)
        return RuntimeProviderError::Unavailable;
    const bool sequence_bound = BindText(statement, 1, receipt.provider_id) &&
        BindText(statement, 2, receipt.provider_session_id);
    const int sequence_step = sequence_bound ? sqlite3_step(statement) : SQLITE_ERROR;
    const std::uint64_t last_sequence = sequence_step == SQLITE_ROW ?
        static_cast<std::uint64_t>(sqlite3_column_int64(statement, 0)) : 0;
    sqlite3_finalize(statement);
    if (sequence_step != SQLITE_ROW && sequence_step != SQLITE_DONE)
        return RuntimeProviderError::Unavailable;
    if (receipt.provider_sequence <= last_sequence)
        return RuntimeProviderError::SequenceRegression;

    if (sqlite3_prepare_v2(database_,
        "INSERT INTO provider_receipt_replays(provider_id,session_id,core_nonce,request_id,idempotency_key,provider_sequence) "
        "VALUES(?1,?2,?3,?4,?5,?6)",
        -1, &statement, nullptr) != SQLITE_OK)
        return RuntimeProviderError::Unavailable;
    const bool replay_bound = BindText(statement, 1, receipt.provider_id) &&
        BindText(statement, 2, receipt.provider_session_id) && BindText(statement, 3, receipt.core_nonce) &&
        BindText(statement, 4, receipt.request_id) && BindText(statement, 5, receipt.idempotency_key) &&
        sqlite3_bind_int64(statement, 6, static_cast<sqlite3_int64>(receipt.provider_sequence)) == SQLITE_OK;
    const int insert_result = replay_bound ? sqlite3_step(statement) : SQLITE_ERROR;
    const int insert_error = sqlite3_extended_errcode(database_);
    const bool inserted = insert_result == SQLITE_DONE;
    sqlite3_finalize(statement);
    if (!inserted)
        return insert_error == SQLITE_CONSTRAINT_PRIMARYKEY || insert_error == SQLITE_CONSTRAINT_UNIQUE ?
            RuntimeProviderError::ReplayDetected : RuntimeProviderError::Unavailable;

    if (sqlite3_prepare_v2(database_,
        "INSERT INTO provider_session_sequences(provider_id,session_id,last_sequence) VALUES(?1,?2,?3) "
        "ON CONFLICT(provider_id,session_id) DO UPDATE SET last_sequence=excluded.last_sequence "
        "WHERE excluded.last_sequence>provider_session_sequences.last_sequence",
        -1, &statement, nullptr) != SQLITE_OK)
        return RuntimeProviderError::Unavailable;
    const bool update_bound = BindText(statement, 1, receipt.provider_id) &&
        BindText(statement, 2, receipt.provider_session_id) &&
        sqlite3_bind_int64(statement, 3, static_cast<sqlite3_int64>(receipt.provider_sequence)) == SQLITE_OK;
    const bool advanced = update_bound && sqlite3_step(statement) == SQLITE_DONE &&
        sqlite3_changes(database_) == 1;
    sqlite3_finalize(statement);
    if (!advanced || !transaction.Commit())
        return RuntimeProviderError::Unavailable;
    return RuntimeProviderError::Ok;
}

bool SqliteProviderReceiptReplayGuard::Durable() const noexcept
{
    return ready_;
}

} // namespace sovereign::workspace_runtime
