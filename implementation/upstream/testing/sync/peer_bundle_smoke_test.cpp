#include "peer_bundle.hpp"
#include "test_require.hpp"

#include <openssl/evp.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#ifndef _WIN32
#include <sys/stat.h>
#endif

using namespace sovereign;
using namespace sovereign::sync;

namespace
{
std::string Sha256(const std::string& value)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &size,
            EVP_sha256(), nullptr) != 1)
        return {};
    static constexpr char digits[] = "0123456789abcdef";
    std::string output;
    output.reserve(size * 2);
    for (unsigned int i = 0; i < size; ++i)
    {
        output.push_back(digits[digest[i] >> 4U]);
        output.push_back(digits[digest[i] & 0x0fU]);
    }
    return output;
}

bool ReplaceMemoryDigest(const std::filesystem::path& manifest, const std::string& digest)
{
    std::ifstream input(manifest, std::ios::binary);
    if (!input) return false;
    std::vector<std::string> lines;
    std::string line;
    bool replaced = false;
    while (std::getline(input, line))
    {
        if (line.rfind("sha256_memory=", 0) == 0)
        {
            line = "sha256_memory=" + digest;
            replaced = true;
        }
        lines.push_back(line);
    }
    if (!input.eof() || !replaced) return false;
    std::ofstream output(manifest, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    for (const auto& item : lines)
        output << item << '\n';
    return output.good();
}

bool ReadText(const std::filesystem::path& path, std::string& output)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    output.assign(std::istreambuf_iterator<char>(input), {});
    return !input.bad();
}
}

int main()
{
    const auto root = std::filesystem::temp_directory_path() / "sov_peer_bundle_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    PrincipalId actor{};
    actor.bytes[0] = 9;

    goals::GoalsService source_goals;
    memory::MemoryEngine source_memory;
    semantic::SemanticStore source_semantic;
    audit::AuditLog source_audit;
    SyncService source_journal;
    REQUIRE(source_goals.Open(root / "source" / "goals") == goals::GoalsError::Ok);
    REQUIRE(source_memory.Open(root / "source" / "memory") == memory::MemoryError::Ok);
    REQUIRE(source_semantic.Open(root / "source" / "semantic") == semantic::SemanticError::Ok);
    REQUIRE(source_audit.Open(root / "source" / "audit") == audit::AuditError::Ok);
    REQUIRE(source_journal.Open(root / "source" / "sync") == SyncError::Ok);

    goals::Goal goal;
    goal.workspace_name = "research";
    goal.title = "Local continuity";
    goal.description = ""; // Empty trailing TSV field must round-trip.
    goal.priority = 80;
    REQUIRE(source_goals.Create(goal).Ok());

    memory::MemoryRecord memory_record;
    memory_record.metadata.workspace = "research";
    memory_record.body = "Validate local recovery";
    memory_record.tags = {"continuity,primary", "owner\\approved"}; // Delimiters must round-trip.
    REQUIRE(source_memory.Append(memory_record).Ok());

    PeerBundleService source_peer(
        source_goals, source_memory, source_semantic, source_audit, source_journal,
        root / "source");
    const auto exported = source_peer.ExportTo(root / "bundles", actor, {"research"});
    REQUIRE(exported.Ok());

    const auto inspected = source_peer.Inspect(exported.value.path);
    REQUIRE(inspected.Ok());
    REQUIRE(inspected.value.goals == 1);
    REQUIRE(inspected.value.memory == 1);
#ifndef _WIN32
    struct stat bundle_metadata{};
    REQUIRE(::stat(exported.value.path.c_str(), &bundle_metadata) == 0);
    REQUIRE((bundle_metadata.st_mode & 0077) == 0);
    for (const auto* filename : {"MANIFEST.txt", "goals.tsv", "memory.tsv"})
    {
        REQUIRE(::stat((std::filesystem::path(exported.value.path) / filename).c_str(),
            &bundle_metadata) == 0);
        REQUIRE((bundle_metadata.st_mode & 0077) == 0);
    }
#endif

    std::string goals_file;
    std::string memory_file;
    std::string manifest;
    REQUIRE(ReadText(std::filesystem::path(exported.value.path) / "goals.tsv", goals_file));
    REQUIRE(ReadText(std::filesystem::path(exported.value.path) / "memory.tsv", memory_file));
    REQUIRE(ReadText(std::filesystem::path(exported.value.path) / "MANIFEST.txt", manifest));
    REQUIRE(goals_file.rfind("workspace\tpriority\tstatus\ttitle\tdescription\n", 0) == 0);
    REQUIRE(memory_file.rfind("workspace\ttags\tbody\n", 0) == 0);
    REQUIRE(manifest.find("format=sovereign-peer-bundle-v2\n") == 0);
    REQUIRE(manifest.find("\ncreated_unix=") != std::string::npos);

    const auto malformed_bundle = root / "malformed-bundle";
    std::filesystem::copy(exported.value.path, malformed_bundle,
        std::filesystem::copy_options::recursive, ec);
    REQUIRE(!ec);
    const std::string malformed_memory = "workspace\ttags\tbody\nresearch\tmissing-body\n";
    {
        std::ofstream output(malformed_bundle / "memory.tsv", std::ios::binary | std::ios::trunc);
        REQUIRE(output.good());
        output << malformed_memory;
        REQUIRE(output.good());
    }
    REQUIRE(ReplaceMemoryDigest(malformed_bundle / "MANIFEST.txt", Sha256(malformed_memory)));

    goals::GoalsService target_goals;
    memory::MemoryEngine target_memory;
    semantic::SemanticStore target_semantic;
    audit::AuditLog target_audit;
    SyncService target_journal;
    REQUIRE(target_goals.Open(root / "target" / "goals") == goals::GoalsError::Ok);
    REQUIRE(target_memory.Open(root / "target" / "memory") == memory::MemoryError::Ok);
    REQUIRE(target_semantic.Open(root / "target" / "semantic") == semantic::SemanticError::Ok);
    REQUIRE(target_audit.Open(root / "target" / "audit") == audit::AuditError::Ok);
    REQUIRE(target_journal.Open(root / "target" / "sync") == SyncError::Ok);

    PeerBundleService target_peer(
        target_goals, target_memory, target_semantic, target_audit, target_journal,
        root / "target");

    // Both file digests are valid, but the memory row is malformed. The valid
    // goal row must not be committed before the complete bundle is validated.
    REQUIRE(target_peer.Inspect(malformed_bundle).Ok());
    const auto rejected = target_peer.ImportFrom(malformed_bundle, actor, {"research"});
    REQUIRE(rejected.error == PeerError::SchemaError);
    REQUIRE(!std::filesystem::exists(root / "target" / ".peer-import-transaction"));
    REQUIRE(target_goals.ListAll().Ok() && target_goals.ListAll().value.empty());
    REQUIRE(target_memory.ListAll().Ok() && target_memory.ListAll().value.empty());
    REQUIRE(target_semantic.Size().Ok() && target_semantic.Size().value == 0);
    REQUIRE(target_journal.List().Ok() && target_journal.List().value.empty());
    REQUIRE(target_audit.List().Ok() && target_audit.List().value.empty());

    const auto imported = target_peer.ImportFrom(exported.value.path, actor, {"research"});
    REQUIRE(imported.Ok());
    REQUIRE(imported.value.goals == 1);
    REQUIRE(imported.value.memory == 1);
    REQUIRE(imported.value.semantic == 1);
    REQUIRE(!std::filesystem::exists(root / "target" / ".peer-import-transaction"));
    const auto imported_goals = target_goals.ListAll();
    REQUIRE(imported_goals.Ok() && imported_goals.value.size() == 1);
    REQUIRE(imported_goals.value[0].description.empty());
    const auto imported_memory = target_memory.ListAll();
    REQUIRE(imported_memory.Ok() && imported_memory.value.size() == 1);
    REQUIRE(imported_memory.value[0].tags.size() == 2);
    REQUIRE(imported_memory.value[0].tags[0] == "continuity,primary");
    REQUIRE(imported_memory.value[0].tags[1] == "owner\\approved");
    REQUIRE(imported_memory.value[0].body == "Validate local recovery");
    REQUIRE(target_semantic.Size().Ok() && target_semantic.Size().value == 1);
    REQUIRE(target_journal.List().Ok() && target_journal.List().value.size() == 1);
    REQUIRE(target_audit.List().Ok() && target_audit.List().value.size() == 1);

    REQUIRE(std::string(PeerErrorName(PeerError::PartialCommit)) ==
        "partial_commit_recovery_required");

    // Simulate a crash after two store directories were moved to backup and
    // one replacement directory was already installed. Recovery must restore
    // the complete old set before the host opens any store.
    const auto recovery_root = root / "recovery-rollback";
    const auto transaction = recovery_root / ".peer-import-transaction";
    for (const auto* store : {"goals", "memory", "semantic", "audit", "sync"})
    {
        std::filesystem::create_directories(recovery_root / store);
        std::ofstream(recovery_root / store / "sentinel") << "original\n";
    }
    std::filesystem::create_directories(transaction / "backup");
    std::filesystem::create_directories(transaction / "staged");
    std::filesystem::rename(recovery_root / "goals", transaction / "backup" / "goals");
    std::filesystem::create_directories(recovery_root / "goals");
    std::ofstream(recovery_root / "goals" / "sentinel") << "replacement\n";
    std::filesystem::rename(recovery_root / "memory", transaction / "backup" / "memory");
    std::string recovery_detail;
    REQUIRE(PeerBundleService::RecoverInterruptedImport(recovery_root, recovery_detail));
    REQUIRE(recovery_detail == "uncommitted_transaction_rolled_back");
    for (const auto* store : {"goals", "memory", "semantic", "audit", "sync"})
    {
        std::string sentinel;
        REQUIRE(ReadText(recovery_root / store / "sentinel", sentinel));
        REQUIRE(sentinel == "original\n");
    }
    REQUIRE(!std::filesystem::exists(transaction));

    // A durable commit marker makes the replacement set authoritative; startup
    // recovery only removes leftover backups and does not roll back committed data.
    const auto committed_root = root / "recovery-committed";
    const auto committed_txn = committed_root / ".peer-import-transaction";
    std::filesystem::create_directories(committed_txn / "backup");
    std::filesystem::create_directories(committed_txn / "staged");
    for (const auto* store : {"goals", "memory", "semantic", "audit", "sync"})
    {
        std::filesystem::create_directories(committed_root / store);
        std::ofstream(committed_root / store / "sentinel") << "replacement\n";
    }
    // Simulate a crash during committed cleanup after only part of the backup
    // tree has been removed. COMMITTED must remain authoritative.
    for (const auto* store : {"goals", "memory"})
    {
        std::filesystem::create_directories(committed_txn / "backup" / store);
        std::ofstream(committed_txn / "backup" / store / "sentinel") << "original\n";
    }
    std::ofstream(committed_txn / "COMMITTED", std::ios::binary) << "committed\n";
    REQUIRE(PeerBundleService::RecoverInterruptedImport(committed_root, recovery_detail));
    REQUIRE(recovery_detail == "committed_transaction_cleaned");
    for (const auto* store : {"goals", "memory", "semantic", "audit", "sync"})
    {
        std::string sentinel;
        REQUIRE(ReadText(committed_root / store / "sentinel", sentinel));
        REQUIRE(sentinel == "replacement\n");
    }
    REQUIRE(!std::filesystem::exists(committed_txn));

    // Simulate a crash after durable backup/staging deletion and commit-marker
    // removal, but before removal of the now-empty transaction directory.
    // Recovery must retain the complete new set rather than infer rollback.
    const auto cleanup_root = root / "recovery-final-cleanup";
    const auto cleanup_txn = cleanup_root / ".peer-import-transaction";
    std::filesystem::create_directories(cleanup_txn);
    for (const auto* store : {"goals", "memory", "semantic", "audit", "sync"})
    {
        std::filesystem::create_directories(cleanup_root / store);
        std::ofstream(cleanup_root / store / "sentinel") << "replacement\n";
    }
    REQUIRE(PeerBundleService::RecoverInterruptedImport(cleanup_root, recovery_detail));
    REQUIRE(recovery_detail == "committed_transaction_cleanup_completed");
    for (const auto* store : {"goals", "memory", "semantic", "audit", "sync"})
    {
        std::string sentinel;
        REQUIRE(ReadText(cleanup_root / store / "sentinel", sentinel));
        REQUIRE(sentinel == "replacement\n");
    }
    REQUIRE(!std::filesystem::exists(cleanup_txn));

    source_goals.Close();
    source_memory.Close();
    source_semantic.Close();
    source_audit.Close();
    source_journal.Close();
    target_goals.Close();
    target_memory.Close();
    target_semantic.Close();
    target_audit.Close();
    target_journal.Close();
    std::filesystem::remove_all(root, ec);
    return 0;
}
