#pragma once

// Scoped local-first peer bundles. Workspace selection is mandatory; no
// credentials, global audit log, or executable actions are included.

#include "audit_log.hpp"
#include "goals_service.hpp"
#include "memory_engine.hpp"
#include "semantic_store.hpp"
#include "sync_service.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace sovereign::sync
{

enum class PeerError : std::uint8_t
{
    Ok = 0,
    InvalidArgument,
    IOError,
    SchemaError,
    InvalidScope,
    IntegrityFailure,
    UnsupportedVersion,
    PartialCommit
};

[[nodiscard]] const char* PeerErrorName(PeerError error) noexcept;

template <typename T>
struct PeerResult
{
    PeerError error{PeerError::Ok};
    T value{};
    [[nodiscard]] bool Ok() const noexcept
    {
        return error == PeerError::Ok;
    }
};

struct PeerBundleSummary
{
    std::size_t goals{0};
    std::size_t memory{0};
    std::size_t semantic{0};
    std::size_t audit{0};
    std::string path;
    std::string content_digest;
    std::vector<std::string> workspaces;
};

struct PeerBundleInspection
{
    std::size_t goals{0};
    std::size_t memory{0};
    std::string content_digest;
    std::string goals_digest;
    std::string memory_digest;
    std::vector<std::string> workspaces;
};

class PeerBundleService
{
public:
    PeerBundleService(
        goals::GoalsService& goals,
        memory::MemoryEngine& memory,
        semantic::SemanticStore& semantic,
        audit::AuditLog& audit,
        SyncService& journal,
        std::filesystem::path data_root);

    // Recover a directory-swap transaction before any Core stores are opened.
    static bool RecoverInterruptedImport(
        const std::filesystem::path& data_root,
        std::string& detail);

    // Export only the explicitly selected workspace set.
    PeerResult<PeerBundleSummary> ExportTo(
        const std::filesystem::path& dest_dir,
        const PrincipalId& actor,
        const std::vector<std::string>& workspaces);

    // Read-only inspection verifies the v2 manifest and file digests; this is
    // integrity checking, not a peer signature or authentication mechanism.
    PeerResult<PeerBundleInspection> Inspect(
        const std::filesystem::path& bundle_dir) const;

    // Import only when the caller's approved workspace set exactly matches
    // the manifest scope and its content digests verify. Peer authentication
    // and bundle encryption are separate, not-yet-implemented protocols.
    PeerResult<PeerBundleSummary> ImportFrom(
        const std::filesystem::path& bundle_dir,
        const PrincipalId& actor,
        const std::vector<std::string>& expected_workspaces);

private:
    PeerBundleService(
        goals::GoalsService& goals,
        memory::MemoryEngine& memory,
        semantic::SemanticStore& semantic,
        audit::AuditLog& audit,
        SyncService& journal,
        std::filesystem::path data_root,
        bool transaction_enabled);

    PeerResult<PeerBundleSummary> ImportDirect(
        const std::filesystem::path& bundle_dir,
        const PrincipalId& actor,
        const std::vector<std::string>& expected_workspaces);
    PeerResult<PeerBundleSummary> ImportTransactional(
        const std::filesystem::path& bundle_dir,
        const PrincipalId& actor,
        const std::vector<std::string>& expected_workspaces);

    goals::GoalsService& goals_;
    memory::MemoryEngine& memory_;
    semantic::SemanticStore& semantic_;
    audit::AuditLog& audit_;
    SyncService& journal_;
    std::filesystem::path data_root_;
    bool transaction_enabled_{true};
};

} // namespace sovereign::sync
