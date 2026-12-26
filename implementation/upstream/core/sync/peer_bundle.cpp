#include "peer_bundle.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string_view>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace sovereign::sync
{
namespace
{

std::uint64_t Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

std::string Hex(const unsigned char* bytes, std::size_t size)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(size * 2, '0');
    for (std::size_t i = 0; i < size; ++i)
    {
        out[i * 2] = kHex[(bytes[i] >> 4) & 0x0f];
        out[i * 2 + 1] = kHex[bytes[i] & 0x0f];
    }
    return out;
}

std::string Hex16(const std::array<std::uint8_t, 16>& bytes)
{
    return Hex(bytes.data(), bytes.size());
}

std::string CleanTsv(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (const char c : value)
        out.push_back((c == '\t' || c == '\n' || c == '\r') ? ' ' : c);
    return out;
}

std::vector<std::string> Split(const std::string& value, char delimiter)
{
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= value.size(); ++i)
    {
        if (i == value.size() || value[i] == delimiter)
        {
            out.emplace_back(value.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

std::string Join(const std::vector<std::string>& values, char delimiter)
{
    std::string out;
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (i) out.push_back(delimiter);
        out += values[i];
    }
    return out;
}

bool NormalizeWorkspaces(
    const std::vector<std::string>& input,
    std::vector<std::string>& output)
{
    if (input.empty()) return false;
    output = input;
    std::sort(output.begin(), output.end());
    if (std::adjacent_find(output.begin(), output.end()) != output.end())
        return false;
    return std::all_of(output.begin(), output.end(), [](const std::string& slug) {
        return !slug.empty() && slug.size() <= 64 &&
            std::all_of(slug.begin(), slug.end(), [](unsigned char c) {
                return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
            });
    });
}

bool IsRegularNonSymlink(const std::filesystem::path& path)
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    return !ec && std::filesystem::is_regular_file(status) &&
           !std::filesystem::is_symlink(status);
}

std::string Sha256File(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (!context) return {};
    bool ok = EVP_DigestInit_ex(context, EVP_sha256(), nullptr) == 1;
    std::array<char, 16384> buffer{};
    while (ok && input)
    {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0)
            ok = EVP_DigestUpdate(context, buffer.data(), static_cast<std::size_t>(count)) == 1;
    }
    if (input.bad()) ok = false;
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (ok) ok = EVP_DigestFinal_ex(context, digest.data(), &digest_size) == 1;
    EVP_MD_CTX_free(context);
    return ok ? Hex(digest.data(), digest_size) : std::string{};
}

std::string Sha256Text(const std::string& value)
{
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (!context) return {};
    const bool init_ok = EVP_DigestInit_ex(context, EVP_sha256(), nullptr) == 1;
    const bool update_ok = init_ok && EVP_DigestUpdate(context, value.data(), value.size()) == 1;
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    const bool final_ok = update_ok && EVP_DigestFinal_ex(context, digest.data(), &digest_size) == 1;
    EVP_MD_CTX_free(context);
    return final_ok ? Hex(digest.data(), digest_size) : std::string{};
}

bool ReadBoundedText(
    const std::filesystem::path& path,
    std::size_t maximum_bytes,
    std::string& output)
{
    if (!IsRegularNonSymlink(path)) return false;
#ifndef _WIN32
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat metadata{};
    bool ok = ::fstat(fd, &metadata) == 0 && S_ISREG(metadata.st_mode) &&
        metadata.st_nlink == 1 && metadata.st_size >= 0 &&
        static_cast<std::uint64_t>(metadata.st_size) <= maximum_bytes;
    if (ok)
    {
        output.resize(static_cast<std::size_t>(metadata.st_size));
        std::size_t offset = 0;
        while (offset < output.size())
        {
            const auto count = ::read(fd, output.data() + offset, output.size() - offset);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) { ok = false; break; }
            offset += static_cast<std::size_t>(count);
        }
        char extra{};
        if (ok && ::read(fd, &extra, 1) != 0) ok = false;
    }
    const bool closed = ::close(fd) == 0;
    return ok && closed;
#else
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > maximum_bytes) return false;
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    output.assign(std::istreambuf_iterator<char>(input), {});
    return !input.bad() && output.size() == size;
#endif
}

bool ReadManifest(
    const std::filesystem::path& path,
    std::map<std::string, std::string>& values,
    std::string& raw)
{
    if (!ReadBoundedText(path, 64U * 1024U, raw) || raw.empty() || raw.back() != '\n')
        return false;
    std::istringstream lines(raw);
    std::string line;
    while (std::getline(lines, line))
    {
        if (line.empty() || line.size() > 8192) return false;
        const auto split = line.find('=');
        if (split == std::string::npos || split == 0 || split + 1 >= line.size())
            return false;
        if (!values.emplace(line.substr(0, split), line.substr(split + 1)).second)
            return false;
    }
    static const std::set<std::string> required{
        "format", "created_unix", "actor", "workspaces", "goals", "memory",
        "audit", "sha256_goals", "sha256_memory", "note"};
    std::set<std::string> actual;
    for (const auto& [key, value] : values)
    {
        (void)value;
        actual.insert(key);
    }
    return actual == required;
}

bool ParseUnsigned(std::string_view value, std::uint64_t& output)
{
    if (value.empty()) return false;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), output);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size();
}

bool IsHexDigest(std::string_view value)
{
    return value.size() == 64 && std::all_of(value.begin(), value.end(),
        [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        });
}

bool ParseTsv(const std::string& line, std::vector<std::string>& fields)
{
    if (line.size() > 1024U * 1024U) return false;
    fields.clear();
    std::size_t start = 0;
    for (std::size_t i = 0; i <= line.size(); ++i)
    {
        if (i == line.size() || line[i] == '\t')
        {
            fields.emplace_back(line.substr(start, i - start));
            start = i + 1;
        }
    }
    return !fields.empty();
}

std::string JoinTags(const std::vector<std::string>& tags)
{
    std::string output;
    for (std::size_t i = 0; i < tags.size(); ++i)
    {
        if (i != 0) output.push_back(',');
        for (const char value : tags[i])
        {
            if (value == ',' || value == '\\') output.push_back('\\');
            output.push_back(value);
        }
    }
    return output;
}

bool ValidTags(const std::vector<std::string>& tags)
{
    return tags.size() <= 64 && std::all_of(tags.begin(), tags.end(),
        [](const std::string& tag) { return !tag.empty() && tag.size() <= 256; });
}

bool ParseTags(std::string_view input, std::vector<std::string>& tags)
{
    tags.clear();
    if (input.empty()) return true;
    std::string current;
    bool escaped = false;
    for (const char value : input)
    {
        if (escaped)
        {
            if (value != ',' && value != '\\') return false;
            current.push_back(value);
            escaped = false;
        }
        else if (value == '\\')
        {
            escaped = true;
        }
        else if (value == ',')
        {
            if (current.empty()) return false;
            tags.push_back(std::move(current));
            current.clear();
        }
        else
        {
            current.push_back(value);
        }
    }
    if (escaped || current.empty()) return false;
    tags.push_back(std::move(current));
    return tags.size() <= 64 && std::all_of(tags.begin(), tags.end(),
        [](const std::string& tag) { return tag.size() <= 256; });
}

constexpr std::array<const char*, 5> kPeerImportStores{
    "goals", "memory", "semantic", "audit", "sync"};

bool ExistsNoFollow(const std::filesystem::path& path, bool& exists)
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec == std::errc::no_such_file_or_directory)
    {
        exists = false;
        return true;
    }
    if (ec) return false;
    exists = status.type() != std::filesystem::file_type::not_found;
    return true;
}

bool IsSafeDirectory(const std::filesystem::path& path)
{
    bool exists = false;
    if (!ExistsNoFollow(path, exists) || !exists) return false;
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    return !ec && std::filesystem::is_directory(status) &&
        !std::filesystem::is_symlink(status);
}

bool SyncDirectory(const std::filesystem::path& path)
{
#ifndef _WIN32
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    const bool synced = ::fsync(fd) == 0;
    const bool closed = ::close(fd) == 0;
    return synced && closed;
#else
    (void)path;
    return true;
#endif
}

bool SyncTree(const std::filesystem::path& root)
{
#ifndef _WIN32
    if (!IsSafeDirectory(root)) return false;
    std::vector<std::filesystem::path> directories{root};
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end;
         !ec && it != end; it.increment(ec))
    {
        const auto status = it->symlink_status(ec);
        if (ec || std::filesystem::is_symlink(status)) return false;
        if (std::filesystem::is_directory(status))
        {
            directories.push_back(it->path());
            continue;
        }
        if (!std::filesystem::is_regular_file(status)) return false;
        const int fd = ::open(it->path().c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) return false;
        struct stat metadata{};
        const bool safe = ::fstat(fd, &metadata) == 0 && S_ISREG(metadata.st_mode);
        const bool synced = safe && ::fsync(fd) == 0;
        const bool closed = ::close(fd) == 0;
        if (!safe || !synced || !closed) return false;
    }
    if (ec) return false;
    std::sort(directories.begin(), directories.end(),
        [](const auto& left, const auto& right) {
            return std::distance(left.begin(), left.end()) >
                std::distance(right.begin(), right.end());
        });
    for (const auto& directory : directories)
        if (!SyncDirectory(directory)) return false;
    return true;
#else
    (void)root;
    return true;
#endif
}

bool WriteCommitMarker(const std::filesystem::path& marker)
{
#ifndef _WIN32
    const int fd = ::open(marker.c_str(),
        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
        S_IRUSR | S_IWUSR);
    if (fd < 0) return false;
    constexpr std::string_view value = "committed\n";
    std::size_t offset = 0;
    bool ok = true;
    while (offset < value.size())
    {
        const auto count = ::write(fd, value.data() + offset, value.size() - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { ok = false; break; }
        offset += static_cast<std::size_t>(count);
    }
    if (ok && ::fsync(fd) != 0) ok = false;
    if (::close(fd) != 0) ok = false;
    if (!ok)
    {
        (void)::unlink(marker.c_str());
        (void)SyncDirectory(marker.parent_path());
    }
    return ok;
#else
    std::ofstream output(marker, std::ios::binary | std::ios::out);
    if (!output) return false;
    output << "committed\n";
    output.flush();
    const bool ok = output.good();
    output.close();
    if (!ok)
    {
        std::error_code ec;
        std::filesystem::remove(marker, ec);
    }
    return ok;
#endif
}

bool RemoveTree(const std::filesystem::path& path)
{
    bool exists = false;
    if (!ExistsNoFollow(path, exists)) return false;
    if (!exists) return true;
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    return !ec;
}

bool CleanupCommittedTransaction(
    const std::filesystem::path& data_root,
    const std::filesystem::path& transaction)
{
    // Keep COMMITTED durable until every backup and staged directory has
    // been removed and that removal has been synchronized. A crash during
    // cleanup must never expose a partial backup set as an uncommitted swap.
    if (!RemoveTree(transaction / "backup") ||
        !RemoveTree(transaction / "staged") ||
        !SyncDirectory(transaction))
        return false;

    std::error_code ec;
    if (!std::filesystem::remove(transaction / "COMMITTED", ec) || ec)
        return false;
    if (!SyncDirectory(transaction))
        return false;

    return RemoveTree(transaction) && SyncDirectory(data_root);
}

bool CopyStoreDirectory(
    const std::filesystem::path& source,
    const std::filesystem::path& destination)
{
    if (!IsSafeDirectory(source)) return false;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(source, ec), end;
         !ec && it != end; it.increment(ec))
    {
        const auto status = it->symlink_status(ec);
        if (ec || std::filesystem::is_symlink(status) ||
            (!std::filesystem::is_directory(status) &&
             !std::filesystem::is_regular_file(status)))
            return false;
    }
    if (ec) return false;
    std::filesystem::create_directories(destination, ec);
    if (ec) return false;
    std::filesystem::copy(source, destination,
        std::filesystem::copy_options::recursive |
        std::filesystem::copy_options::overwrite_existing, ec);
    return !ec;
}

bool CommitStagedDirectories(
    const std::filesystem::path& data_root,
    const std::filesystem::path& transaction,
    bool& commit_published)
{
    commit_published = false;
    const auto staged = transaction / "staged";
    const auto backup = transaction / "backup";
    for (const auto* store : kPeerImportStores)
    {
        std::error_code ec;
        std::filesystem::rename(data_root / store, backup / store, ec);
        if (ec) return false;
        std::filesystem::rename(staged / store, data_root / store, ec);
        if (ec) return false;
    }
    if (!SyncDirectory(data_root) || !SyncDirectory(staged) ||
        !SyncDirectory(backup) || !SyncDirectory(transaction))
        return false;
    if (!WriteCommitMarker(transaction / "COMMITTED")) return false;
    if (!SyncDirectory(transaction) || !SyncDirectory(data_root)) return false;
    // From this point the replacement set is durably committed, even if
    // post-commit cleanup later needs startup recovery.
    commit_published = true;
    // Cleanup removes backups first while the durable commit marker remains.
    // If cleanup is interrupted, startup recovery sees COMMITTED and retains
    // the new store set while finishing cleanup.
    return CleanupCommittedTransaction(data_root, transaction);
}

} // namespace

const char* PeerErrorName(PeerError error) noexcept
{
    switch (error)
    {
    case PeerError::Ok: return "ok";
    case PeerError::InvalidArgument: return "invalid_argument";
    case PeerError::IOError: return "io_error";
    case PeerError::SchemaError: return "schema_error";
    case PeerError::InvalidScope: return "invalid_scope";
    case PeerError::IntegrityFailure: return "integrity_failure";
    case PeerError::UnsupportedVersion: return "unsupported_version";
    case PeerError::PartialCommit: return "partial_commit_recovery_required";
    }
    return "unknown_peer_error";
}

PeerBundleService::PeerBundleService(
    goals::GoalsService& goals,
    memory::MemoryEngine& memory,
    semantic::SemanticStore& semantic,
    audit::AuditLog& audit,
    SyncService& journal,
    std::filesystem::path data_root)
    : PeerBundleService(goals, memory, semantic, audit, journal,
        std::move(data_root), true)
{
}

PeerBundleService::PeerBundleService(
    goals::GoalsService& goals,
    memory::MemoryEngine& memory,
    semantic::SemanticStore& semantic,
    audit::AuditLog& audit,
    SyncService& journal,
    std::filesystem::path data_root,
    bool transaction_enabled)
    : goals_(goals)
    , memory_(memory)
    , semantic_(semantic)
    , audit_(audit)
    , journal_(journal)
    , data_root_(std::move(data_root))
    , transaction_enabled_(transaction_enabled)
{
}

bool PeerBundleService::RecoverInterruptedImport(
    const std::filesystem::path& data_root,
    std::string& detail)
{
    detail.clear();
    if (data_root.empty() || !IsSafeDirectory(data_root))
    {
        detail = "data_root_missing_or_unsafe";
        return false;
    }
    const auto transaction = data_root / ".peer-import-transaction";
    bool transaction_exists = false;
    if (!ExistsNoFollow(transaction, transaction_exists))
    {
        detail = "transaction_path_unreadable";
        return false;
    }
    if (!transaction_exists)
        return true;
    if (!IsSafeDirectory(transaction))
    {
        detail = "transaction_path_unsafe";
        return false;
    }

    bool marker_exists = false;
    if (!ExistsNoFollow(transaction / "COMMITTED", marker_exists))
    {
        detail = "commit_marker_unreadable";
        return false;
    }
    if (marker_exists)
    {
        std::string marker;
        if (!ReadBoundedText(transaction / "COMMITTED", 64, marker) ||
            marker != "committed\n")
        {
            detail = "commit_marker_invalid";
            return false;
        }
        for (const auto* store : kPeerImportStores)
        {
            if (!IsSafeDirectory(data_root / store))
            {
                detail = std::string("committed_store_missing_or_unsafe:") + store;
                return false;
            }
        }
        if (!CleanupCommittedTransaction(data_root, transaction))
        {
            detail = "committed_transaction_cleanup_failed";
            return false;
        }
        detail = "committed_transaction_cleaned";
        return true;
    }

    const auto backup = transaction / "backup";
    const auto staged = transaction / "staged";
    bool backup_root_exists = false;
    bool staged_root_exists = false;
    if (!ExistsNoFollow(backup, backup_root_exists) ||
        !ExistsNoFollow(staged, staged_root_exists) ||
        (backup_root_exists && !IsSafeDirectory(backup)) ||
        (staged_root_exists && !IsSafeDirectory(staged)))
    {
        detail = "transaction_cleanup_path_unsafe";
        return false;
    }

    // After a committed transaction's backup and staged trees have been
    // durably removed, cleanup removes COMMITTED and then the transaction
    // directory. A crash in that final window leaves no rollback material;
    // all five active stores are therefore the already-committed new set.
    if (!backup_root_exists && !staged_root_exists)
    {
        for (const auto* store : kPeerImportStores)
        {
            if (!IsSafeDirectory(data_root / store))
            {
                detail = std::string("committed_cleanup_store_missing_or_unsafe:") + store;
                return false;
            }
        }
        if (!RemoveTree(transaction) || !SyncDirectory(data_root))
        {
            detail = "committed_transaction_cleanup_failed";
            return false;
        }
        detail = "committed_transaction_cleanup_completed";
        return true;
    }
    for (const auto* store : kPeerImportStores)
    {
        const auto backup_path = backup / store;
        const auto active_path = data_root / store;
        bool backup_exists = false;
        bool active_exists = false;
        if (!ExistsNoFollow(backup_path, backup_exists) ||
            !ExistsNoFollow(active_path, active_exists))
        {
            detail = std::string("rollback_path_unreadable:") + store;
            return false;
        }
        if (backup_exists)
        {
            if (!IsSafeDirectory(backup_path) ||
                (active_exists && !IsSafeDirectory(active_path)))
            {
                detail = std::string("rollback_store_unsafe:") + store;
                return false;
            }
            std::error_code ec;
            if (active_exists)
                std::filesystem::remove_all(active_path, ec);
            if (ec)
            {
                detail = std::string("rollback_remove_failed:") + store;
                return false;
            }
            std::filesystem::rename(backup_path, active_path, ec);
            if (ec)
            {
                detail = std::string("rollback_restore_failed:") + store;
                return false;
            }
        }
        else if (!IsSafeDirectory(active_path))
        {
            detail = std::string("rollback_original_missing:") + store;
            return false;
        }
    }
    if ((backup_root_exists && !SyncDirectory(backup)) ||
        !SyncDirectory(data_root) || !RemoveTree(transaction) ||
        !SyncDirectory(data_root))
    {
        detail = "rollback_cleanup_failed";
        return false;
    }
    detail = "uncommitted_transaction_rolled_back";
    return true;
}

PeerResult<PeerBundleInspection> PeerBundleService::Inspect(
    const std::filesystem::path& bundle_dir) const
{
    PeerResult<PeerBundleInspection> result;
    if (bundle_dir.empty())
    {
        result.error = PeerError::InvalidArgument;
        return result;
    }
    std::error_code ec;
    const auto directory_status = std::filesystem::symlink_status(bundle_dir, ec);
    if (ec || !std::filesystem::is_directory(directory_status) ||
        std::filesystem::is_symlink(directory_status))
    {
        result.error = PeerError::IOError;
        return result;
    }

    std::map<std::string, std::string> manifest;
    std::string raw_manifest;
    if (!ReadManifest(bundle_dir / "MANIFEST.txt", manifest, raw_manifest))
    {
        result.error = PeerError::SchemaError;
        return result;
    }
    if (manifest.at("format") != "sovereign-peer-bundle-v2")
    {
        result.error = PeerError::UnsupportedVersion;
        return result;
    }

    std::uint64_t created = 0;
    std::uint64_t goals_count = 0;
    std::uint64_t memory_count = 0;
    const auto& actor = manifest.at("actor");
    const bool actor_valid = actor.size() == 32 &&
        std::all_of(actor.begin(), actor.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        }) && actor != std::string(32, '0');
    if (!actor_valid || !ParseUnsigned(manifest.at("created_unix"), created) ||
        created == 0 || !ParseUnsigned(manifest.at("goals"), goals_count) ||
        !ParseUnsigned(manifest.at("memory"), memory_count) ||
        goals_count > 100000U || memory_count > 100000U ||
        manifest.at("audit") != "0" ||
        manifest.at("note") != "no_credentials_no_audit_no_auto_execute" ||
        !IsHexDigest(manifest.at("sha256_goals")) ||
        !IsHexDigest(manifest.at("sha256_memory")))
    {
        result.error = PeerError::SchemaError;
        return result;
    }

    auto workspaces = Split(manifest.at("workspaces"), ',');
    std::vector<std::string> normalized;
    if (!NormalizeWorkspaces(workspaces, normalized) || normalized != workspaces)
    {
        result.error = PeerError::InvalidScope;
        return result;
    }

    const auto goals_path = bundle_dir / "goals.tsv";
    const auto memory_path = bundle_dir / "memory.tsv";
    std::string goals_contents;
    std::string memory_contents;
    if (!ReadBoundedText(goals_path, 64U * 1024U * 1024U, goals_contents) ||
        !ReadBoundedText(memory_path, 64U * 1024U * 1024U, memory_contents))
    {
        result.error = PeerError::IOError;
        return result;
    }
    const auto goals_hash = Sha256Text(goals_contents);
    const auto memory_hash = Sha256Text(memory_contents);
    if (goals_hash.empty() || memory_hash.empty() ||
        goals_hash != manifest.at("sha256_goals") ||
        memory_hash != manifest.at("sha256_memory"))
    {
        result.error = PeerError::IntegrityFailure;
        return result;
    }
    result.value.workspaces = std::move(normalized);
    result.value.content_digest = Sha256Text(raw_manifest);
    if (result.value.content_digest.empty())
    {
        result.error = PeerError::IntegrityFailure;
        return result;
    }
    result.value.goals = static_cast<std::size_t>(goals_count);
    result.value.memory = static_cast<std::size_t>(memory_count);
    result.value.goals_digest = goals_hash;
    result.value.memory_digest = memory_hash;
    return result;
}

PeerResult<PeerBundleSummary> PeerBundleService::ExportTo(
    const std::filesystem::path& dest_dir,
    const PrincipalId& actor,
    const std::vector<std::string>& requested_workspaces)
{
    PeerResult<PeerBundleSummary> result;
    std::vector<std::string> workspaces;
    const bool actor_is_nil = std::all_of(actor.bytes.begin(), actor.bytes.end(),
        [](std::uint8_t value) { return value == 0; });
    if (dest_dir.empty() || actor_is_nil ||
        !NormalizeWorkspaces(requested_workspaces, workspaces))
    {
        result.error = PeerError::InvalidScope;
        return result;
    }
    const std::set<std::string> allowed(workspaces.begin(), workspaces.end());
    const auto goals_snapshot = goals_.ListAll();
    const auto memory_snapshot = memory_.ListAll();
    if (!goals_snapshot.Ok() || !memory_snapshot.Ok())
    {
        result.error = PeerError::IOError;
        return result;
    }
    for (const auto& goal : goals_snapshot.value)
    {
        if (allowed.contains(goal.workspace_name) &&
            (goal.title.empty() || goal.priority < 0 || goal.priority > 100 ||
             goal.status < goals::GoalStatus::Active ||
             goal.status > goals::GoalStatus::Cancelled))
        {
            result.error = PeerError::SchemaError;
            return result;
        }
    }
    for (const auto& record : memory_snapshot.value)
    {
        if (allowed.contains(record.metadata.workspace) && !ValidTags(record.tags))
        {
            result.error = PeerError::SchemaError;
            return result;
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(dest_dir, ec);
    if (ec)
    {
        result.error = PeerError::IOError;
        return result;
    }
    auto bundle = dest_dir / ("sovereign-bundle-" + std::to_string(Now()));
    for (unsigned int suffix = 0; std::filesystem::exists(bundle, ec); ++suffix)
        bundle = dest_dir / ("sovereign-bundle-" + std::to_string(Now()) + "-" + std::to_string(suffix + 1));
    std::filesystem::create_directories(bundle, ec);
    if (ec)
    {
        result.error = PeerError::IOError;
        return result;
    }
    std::filesystem::permissions(bundle, std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace, ec);
    if (ec)
    {
        result.error = PeerError::IOError;
        return result;
    }
    PeerBundleSummary summary;
    summary.path = bundle.string();
    summary.workspaces = workspaces;

    {
        std::ofstream out(bundle / "goals.tsv", std::ios::binary | std::ios::trunc);
        if (!out) { result.error = PeerError::IOError; return result; }
        std::filesystem::permissions(bundle / "goals.tsv",
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace, ec);
        if (ec) { result.error = PeerError::IOError; return result; }
        out << "workspace\tpriority\tstatus\ttitle\tdescription\n";
        for (const auto& goal : goals_snapshot.value)
        {
            if (!allowed.contains(goal.workspace_name)) continue;
            out << CleanTsv(goal.workspace_name) << '\t'
                << goal.priority << '\t' << static_cast<int>(goal.status) << '\t'
                << CleanTsv(goal.title) << '\t' << CleanTsv(goal.description) << '\n';
            ++summary.goals;
        }
        if (!out.good()) { result.error = PeerError::IOError; return result; }
    }
    {
        std::ofstream out(bundle / "memory.tsv", std::ios::binary | std::ios::trunc);
        if (!out) { result.error = PeerError::IOError; return result; }
        std::filesystem::permissions(bundle / "memory.tsv",
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace, ec);
        if (ec) { result.error = PeerError::IOError; return result; }
        out << "workspace\ttags\tbody\n";
        for (const auto& record : memory_snapshot.value)
        {
            if (!allowed.contains(record.metadata.workspace)) continue;
            out << CleanTsv(record.metadata.workspace) << '\t'
                << CleanTsv(JoinTags(record.tags)) << '\t'
                << CleanTsv(record.body) << '\n';
            ++summary.memory;
        }
        if (!out.good()) { result.error = PeerError::IOError; return result; }
    }

    const auto goals_hash = Sha256File(bundle / "goals.tsv");
    const auto memory_hash = Sha256File(bundle / "memory.tsv");
    if (goals_hash.empty() || memory_hash.empty())
    {
        result.error = PeerError::IntegrityFailure;
        return result;
    }
    {
        std::ofstream manifest(bundle / "MANIFEST.txt", std::ios::binary | std::ios::trunc);
        if (!manifest) { result.error = PeerError::IOError; return result; }
        std::filesystem::permissions(bundle / "MANIFEST.txt",
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace, ec);
        if (ec) { result.error = PeerError::IOError; return result; }
        manifest << "format=sovereign-peer-bundle-v2\n"
                 << "created_unix=" << Now() << "\n"
                 << "actor=" << Hex16(actor.bytes) << "\n"
                 << "workspaces=" << Join(workspaces, ',') << "\n"
                 << "goals=" << summary.goals << "\n"
                 << "memory=" << summary.memory << "\n"
                 << "audit=0\n"
                 << "sha256_goals=" << goals_hash << "\n"
                 << "sha256_memory=" << memory_hash << "\n"
                 << "note=no_credentials_no_audit_no_auto_execute\n";
        if (!manifest.good()) { result.error = PeerError::IOError; return result; }
    }
    const auto inspection = Inspect(bundle);
    if (!inspection.Ok()) { result.error = inspection.error; return result; }
    summary.content_digest = inspection.value.content_digest;
    summary.audit = 0;
    const auto journaled = journal_.RecordExport(actor, "folder", bundle.string());
    if (!journaled.Ok())
    {
        result.error = PeerError::PartialCommit;
        result.value = summary;
        return result;
    }
    audit::AuditEntry entry;
    entry.category = "sync";
    entry.action = "peer.bundle.export";
    entry.subject = bundle.string();
    entry.detail = "workspaces=" + Join(workspaces, ',') + " digest=" + summary.content_digest;
    if (!audit_.Append(entry).Ok())
    {
        result.error = PeerError::PartialCommit;
        result.value = summary;
        return result;
    }
    result.value = std::move(summary);
    return result;
}

PeerResult<PeerBundleSummary> PeerBundleService::ImportFrom(
    const std::filesystem::path& bundle_dir,
    const PrincipalId& actor,
    const std::vector<std::string>& expected_workspaces)
{
    if (!transaction_enabled_)
        return ImportDirect(bundle_dir, actor, expected_workspaces);
    return ImportTransactional(bundle_dir, actor, expected_workspaces);
}

PeerResult<PeerBundleSummary> PeerBundleService::ImportTransactional(
    const std::filesystem::path& bundle_dir,
    const PrincipalId& actor,
    const std::vector<std::string>& expected_workspaces)
{
    PeerResult<PeerBundleSummary> result;
    std::vector<std::string> expected;
    const bool actor_is_nil = std::all_of(actor.bytes.begin(), actor.bytes.end(),
        [](std::uint8_t value) { return value == 0; });
    if (actor_is_nil || !NormalizeWorkspaces(expected_workspaces, expected))
    {
        result.error = PeerError::InvalidScope;
        return result;
    }
    const auto inspection = Inspect(bundle_dir);
    if (!inspection.Ok())
    {
        result.error = inspection.error;
        return result;
    }
    if (inspection.value.workspaces != expected)
    {
        result.error = PeerError::InvalidScope;
        return result;
    }

    std::string recovery_detail;
    if (!RecoverInterruptedImport(data_root_, recovery_detail))
    {
        result.error = PeerError::IOError;
        return result;
    }

    const auto transaction = data_root_ / ".peer-import-transaction";
    const auto staged_root = transaction / "staged";
    const auto backup_root = transaction / "backup";
    std::error_code ec;
    std::filesystem::create_directory(transaction, ec);
    if (ec)
    {
        result.error = PeerError::IOError;
        return result;
    }
    std::filesystem::permissions(transaction, std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace, ec);
    if (!ec) std::filesystem::create_directories(staged_root, ec);
    if (!ec) std::filesystem::create_directories(backup_root, ec);
    if (!ec) std::filesystem::permissions(staged_root, std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace, ec);
    if (!ec) std::filesystem::permissions(backup_root, std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace, ec);
    if (ec || !SyncDirectory(data_root_) || !SyncDirectory(transaction))
    {
        (void)RecoverInterruptedImport(data_root_, recovery_detail);
        result.error = PeerError::IOError;
        return result;
    }

    const auto close_live = [&]() {
        journal_.Close();
        memory_.Close();
        audit_.Close();
        goals_.Close();
        semantic_.Close();
    };
    const auto open_live = [&]() {
        if (semantic_.Open(data_root_ / "semantic") != semantic::SemanticError::Ok ||
            goals_.Open(data_root_ / "goals") != goals::GoalsError::Ok ||
            audit_.Open(data_root_ / "audit") != audit::AuditError::Ok ||
            memory_.Open(data_root_ / "memory") != memory::MemoryError::Ok ||
            journal_.Open(data_root_ / "sync") != SyncError::Ok)
        {
            journal_.Close();
            memory_.Close();
            audit_.Close();
            goals_.Close();
            semantic_.Close();
            return false;
        }
        return true;
    };

    close_live();
    for (const auto* store : kPeerImportStores)
    {
        if (!SyncTree(data_root_ / store) ||
            !CopyStoreDirectory(data_root_ / store, staged_root / store))
        {
            (void)RecoverInterruptedImport(data_root_, recovery_detail);
            if (!open_live()) result.error = PeerError::PartialCommit;
            else result.error = PeerError::IOError;
            return result;
        }
    }

    semantic::SemanticStore staged_semantic;
    goals::GoalsService staged_goals;
    memory::MemoryEngine staged_memory;
    audit::AuditLog staged_audit;
    SyncService staged_journal;
    const auto close_staged = [&]() {
        staged_journal.Close();
        staged_memory.Close();
        staged_audit.Close();
        staged_goals.Close();
        staged_semantic.Close();
    };
    const bool staged_open =
        staged_semantic.Open(staged_root / "semantic") == semantic::SemanticError::Ok &&
        staged_goals.Open(staged_root / "goals") == goals::GoalsError::Ok &&
        staged_audit.Open(staged_root / "audit") == audit::AuditError::Ok &&
        staged_memory.Open(staged_root / "memory") == memory::MemoryError::Ok &&
        staged_journal.Open(staged_root / "sync") == SyncError::Ok;
    if (!staged_open)
    {
        close_staged();
        (void)RecoverInterruptedImport(data_root_, recovery_detail);
        if (!open_live()) result.error = PeerError::PartialCommit;
        else result.error = PeerError::IOError;
        return result;
    }

    PeerBundleService staged_peer(
        staged_goals, staged_memory, staged_semantic, staged_audit, staged_journal,
        std::filesystem::path{}, false);
    auto staged_result = staged_peer.ImportDirect(bundle_dir, actor, expected);
    close_staged();
    if (staged_result.Ok() && !SyncTree(staged_root))
        staged_result.error = PeerError::IOError;
    if (!staged_result.Ok())
    {
        (void)RecoverInterruptedImport(data_root_, recovery_detail);
        if (!open_live())
        {
            result.error = PeerError::PartialCommit;
            return result;
        }
        result.error = staged_result.error == PeerError::PartialCommit
            ? PeerError::IOError : staged_result.error;
        return result;
    }

    bool commit_published = false;
    if (!CommitStagedDirectories(data_root_, transaction, commit_published))
    {
        const bool recovered = RecoverInterruptedImport(data_root_, recovery_detail);
        if (!recovered)
        {
            result.error = PeerError::PartialCommit;
            return result; // Leave stores closed; startup recovery owns the mixed state.
        }
        const bool commit_was_published = commit_published ||
            recovery_detail == "committed_transaction_cleaned" ||
            recovery_detail == "committed_transaction_cleanup_completed";
        if (!open_live())
        {
            result.error = PeerError::PartialCommit;
            return result;
        }
        result.error = commit_was_published ? PeerError::PartialCommit : PeerError::IOError;
        if (commit_was_published) result.value = staged_result.value;
        return result;
    }

    if (!open_live())
    {
        result.error = PeerError::PartialCommit;
        result.value = staged_result.value;
        return result;
    }
    return staged_result;
}

PeerResult<PeerBundleSummary> PeerBundleService::ImportDirect(
    const std::filesystem::path& bundle_dir,
    const PrincipalId& actor,
    const std::vector<std::string>& expected_workspaces)
{
    PeerResult<PeerBundleSummary> result;
    std::vector<std::string> expected;
    const bool actor_is_nil = std::all_of(actor.bytes.begin(), actor.bytes.end(),
        [](std::uint8_t value) { return value == 0; });
    if (actor_is_nil || !NormalizeWorkspaces(expected_workspaces, expected))
    {
        result.error = PeerError::InvalidScope;
        return result;
    }
    const auto inspection = Inspect(bundle_dir);
    if (!inspection.Ok())
    {
        result.error = inspection.error;
        return result;
    }
    if (inspection.value.workspaces != expected)
    {
        result.error = PeerError::InvalidScope;
        return result;
    }

    // Read the exact bytes to be parsed and recheck their digests. This closes
    // the Inspect-to-import file replacement window before any mutation.
    std::string goals_contents;
    std::string memory_contents;
    if (!ReadBoundedText(bundle_dir / "goals.tsv", 64U * 1024U * 1024U, goals_contents) ||
        !ReadBoundedText(bundle_dir / "memory.tsv", 64U * 1024U * 1024U, memory_contents))
    { result.error = PeerError::IOError; return result; }
    if (Sha256Text(goals_contents) != inspection.value.goals_digest ||
        Sha256Text(memory_contents) != inspection.value.memory_digest)
    { result.error = PeerError::IntegrityFailure; return result; }

    // Phase one is read-only: parse and validate every row in both files before
    // any GoalsService, MemoryEngine, SemanticStore, journal, or audit mutation.
    const std::set<std::string> allowed(expected.begin(), expected.end());
    std::vector<goals::Goal> staged_goals;
    std::vector<memory::MemoryRecord> staged_memory;
    staged_goals.reserve(inspection.value.goals);
    staged_memory.reserve(inspection.value.memory);

    {
        std::istringstream input(goals_contents);
        std::string line;
        if (!std::getline(input, line) ||
            line != "workspace\tpriority\tstatus\ttitle\tdescription")
        { result.error = PeerError::SchemaError; return result; }
        while (std::getline(input, line))
        {
            std::vector<std::string> fields;
            if (!ParseTsv(line, fields) || fields.size() != 5)
            { result.error = PeerError::SchemaError; return result; }
            if (!allowed.contains(fields[0]))
            { result.error = PeerError::InvalidScope; return result; }
            int priority = 0;
            int status = 0;
            const auto parsed_priority = std::from_chars(
                fields[1].data(), fields[1].data() + fields[1].size(), priority);
            const auto parsed_status = std::from_chars(
                fields[2].data(), fields[2].data() + fields[2].size(), status);
            if (parsed_priority.ec != std::errc{} ||
                parsed_priority.ptr != fields[1].data() + fields[1].size() ||
                parsed_status.ec != std::errc{} ||
                parsed_status.ptr != fields[2].data() + fields[2].size() ||
                priority < 0 || priority > 100 ||
                status < static_cast<int>(goals::GoalStatus::Active) ||
                status > static_cast<int>(goals::GoalStatus::Cancelled) ||
                fields[3].empty())
            { result.error = PeerError::SchemaError; return result; }
            goals::Goal goal;
            goal.workspace_name = fields[0];
            goal.priority = priority;
            goal.status = static_cast<goals::GoalStatus>(status);
            goal.title = fields[3];
            goal.description = fields[4];
            staged_goals.push_back(std::move(goal));
            if (staged_goals.size() > inspection.value.goals)
            { result.error = PeerError::SchemaError; return result; }
        }
        if (input.bad() || staged_goals.size() != inspection.value.goals)
        { result.error = PeerError::SchemaError; return result; }
    }

    {
        std::istringstream input(memory_contents);
        std::string line;
        if (!std::getline(input, line) || line != "workspace\ttags\tbody")
        { result.error = PeerError::SchemaError; return result; }
        while (std::getline(input, line))
        {
            std::vector<std::string> fields;
            if (!ParseTsv(line, fields) || fields.size() != 3)
            { result.error = PeerError::SchemaError; return result; }
            if (!allowed.contains(fields[0]))
            { result.error = PeerError::InvalidScope; return result; }
            if (fields[2].empty())
            { result.error = PeerError::SchemaError; return result; }

            memory::MemoryRecord record;
            record.metadata.workspace = fields[0];
            if (!ParseTags(fields[1], record.tags))
            { result.error = PeerError::SchemaError; return result; }
            record.body = fields[2];
            staged_memory.push_back(std::move(record));
            if (staged_memory.size() > inspection.value.memory)
            { result.error = PeerError::SchemaError; return result; }
        }
        if (input.bad() || staged_memory.size() != inspection.value.memory)
        { result.error = PeerError::SchemaError; return result; }
    }

    PeerBundleSummary summary;
    summary.path = bundle_dir.string();
    summary.workspaces = expected;
    summary.content_digest = inspection.value.content_digest;

    // Phase two applies only fully validated records. The backing stores do not
    // yet expose a cross-store transaction API, so persistence failures after
    // the first successful write are reported explicitly as PartialCommit.
    bool journal_published = false;
    const auto fail_commit = [&](PeerError cause) {
        result.error = (summary.goals != 0 || summary.memory != 0 ||
            summary.semantic != 0 || journal_published) ? PeerError::PartialCommit : cause;
        result.value = summary;
        return result;
    };

    for (const auto& goal : staged_goals)
    {
        const auto added = goals_.Create(goal);
        if (!added.Ok()) return fail_commit(PeerError::IOError);
        ++summary.goals;
    }
    for (const auto& record : staged_memory)
    {
        const auto appended = memory_.Append(record);
        if (!appended.Ok()) return fail_commit(PeerError::IOError);
        ++summary.memory;
        const auto indexed = semantic_.Upsert(
            record.body, record.tags, record.metadata.workspace, actor);
        if (!indexed.Ok()) return fail_commit(PeerError::IOError);
        ++summary.semantic;
    }

    summary.audit = 0;
    const auto journaled = journal_.RecordImport(actor, "folder", bundle_dir.string());
    if (!journaled.Ok()) return fail_commit(PeerError::IOError);
    journal_published = true;
    audit::AuditEntry entry;
    entry.category = "sync";
    entry.action = "peer.bundle.import";
    entry.subject = bundle_dir.string();
    entry.detail = "workspaces=" + Join(expected, ',') + " digest=" + summary.content_digest;
    if (!audit_.Append(entry).Ok()) return fail_commit(PeerError::IOError);

    result.value = std::move(summary);
    return result;
}

} // namespace sovereign::sync
