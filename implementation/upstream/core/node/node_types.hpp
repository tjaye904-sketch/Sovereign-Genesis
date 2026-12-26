#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace sovereign::node
{

using NodeId = std::array<std::uint8_t, 16>;

enum class NodeKind : std::uint8_t
{
    LocalHost = 1,
    Peer = 2,
    WorkspaceBound = 3,
    Candidate = 4,
};

enum class LocalNodeKind : std::uint8_t
{
    Container = 1,
    Sandbox = 2,
    VM = 3,
};

enum class NodeExecutionAdapter : std::uint8_t
{
    NixosHost = 1,
    NixosVM = 2,
};

inline constexpr char kNixos2611OperatingSystemOption[] = "nixos";
inline constexpr char kNixos2611OperatingSystemVersion[] = "26.11";

enum class WorkspaceMigrationState : std::uint8_t
{
    Local = 1,
    Prepared = 2,
    // Legacy L76 metadata-only completion; no data transfer was performed.
    MetadataOnly = 3,
    // Reserved for a future runtime-backed, data-verified migration.
    Migrated = 4,
};

enum class CorePromotionState : std::uint8_t
{
    SingleMachine = 1,
    PromotionPlanned = 2,
    DedicatedFederationNode = 3,
};

enum class NodeHealth : std::uint8_t
{
    Unknown = 0,
    Healthy = 1,
    Degraded = 2,
    Offline = 3,
};

enum class NodeError : std::uint8_t
{
    Ok = 0,
    NotFound,
    AlreadyExists,
    InvalidArgument,
    StorageFailure,
    NotOpen,
    RuntimeUnavailable,
    EntropyUnavailable,
};

template <typename T>
struct Result
{
    NodeError error{NodeError::Ok};
    T value{};
    [[nodiscard]] bool Ok() const noexcept { return error == NodeError::Ok; }
};

template <>
struct Result<void>
{
    NodeError error{NodeError::Ok};
    [[nodiscard]] bool Ok() const noexcept { return error == NodeError::Ok; }
    static Result OkRes() { return {}; }
    static Result Err(NodeError e) { return Result{e}; }
};

struct PlanRouteDecision
{
    bool allowed{false};
    std::string workspace;
    std::string action;
    std::string capability_id;
    std::string workspace_context_identity;
    std::string node_id_hex;
    std::string node_name;
    std::string endpoint;
    NodeHealth health{NodeHealth::Unknown};
    std::string reason;
};

struct NodeExecutionReport
{
    bool executed{false};
    std::string workspace;
    std::string action;
    std::string capability_id;
    std::string workspace_context_identity;
    std::string node_id_hex;
    std::string node_name;
    std::string endpoint;
    std::string output;
    std::string reason;
};

struct DiscoveredCandidate { std::string name, endpoint, substrate, role_hint; std::uint32_t cpu_cores{1}; std::uint64_t ram_mb{0}; bool has_ollama{false}, has_ssh{false}, has_sovereign_daemon{false}, staged{false}; };

struct FleetSummary
{
    std::size_t total_nodes{0};
    std::size_t healthy_nodes{0};
    std::size_t bound_workspaces{0};
    std::size_t target_capacity{16};
};

struct LocalNodeContract
{
    LocalNodeKind kind{LocalNodeKind::Container};
    std::string workspace_slug;
    std::string profile_path;
    std::string data_dir;
    bool network_none{true};
    bool authority{false};
    std::string operating_system;
    std::string os_version;
    std::string substrate;
    std::string tools_profile;
    std::string environment_profile;
    WorkspaceMigrationState migration_state{WorkspaceMigrationState::Local};
    std::string migration_source;
    std::string migration_target;
    std::string storage_identity;
};

struct CorePromotionMetadata
{
    CorePromotionState state{CorePromotionState::SingleMachine};
    std::string source_location{"single-machine"};
    std::string target_node;
    std::string continuity_identity{"sovereign-core"};
    bool identity_continuity{true};
    bool governance_continuity{true};
};

struct NodeConformanceProfile
{
    NodeExecutionAdapter adapter{NodeExecutionAdapter::NixosHost};
    std::string name;
    std::string profile_path;
    std::string data_dir;
    bool network_none{true};
    bool authority{false};
    std::string operating_system;
    std::string os_version;
    std::string substrate;
    std::string tools_profile;
    std::string environment_profile;
};

struct NodeRecord
{
    NodeId id{};
    std::string name;
    NodeKind kind{NodeKind::LocalHost};
    NodeHealth health{NodeHealth::Unknown};
    std::uint64_t last_heartbeat_unix{0};
    std::string endpoint; // optional host:port or local
    std::string workspace_name; // L2.3 binding (empty = unbound)
    std::vector<std::string> capabilities; // L2.4 projected capability ids
    LocalNodeContract contract{};
    bool hosts_federation_core{false};
};

inline const char* KindName(NodeKind k)
{
    switch (k)
    {
    case NodeKind::LocalHost: return "local_host";
    case NodeKind::Peer: return "peer";
    case NodeKind::WorkspaceBound: return "workspace_bound";
    case NodeKind::Candidate: return "candidate";
    }
    return "unknown";
}

inline const char* KindName(LocalNodeKind k)
{
    switch (k)
    {
    case LocalNodeKind::Container: return "container";
    case LocalNodeKind::Sandbox: return "sandbox";
    case LocalNodeKind::VM: return "vm";
    }
    return "unknown";
}

inline const char* Name(NodeExecutionAdapter adapter) noexcept
{
    switch (adapter)
    {
    case NodeExecutionAdapter::NixosHost: return "nixos_host";
    case NodeExecutionAdapter::NixosVM: return "nixos_vm";
    }
    return "unknown";
}

inline const char* Name(WorkspaceMigrationState state) noexcept
{
    switch (state)
    {
    case WorkspaceMigrationState::Local: return "local";
    case WorkspaceMigrationState::Prepared: return "prepared";
    case WorkspaceMigrationState::MetadataOnly: return "metadata_only";
    case WorkspaceMigrationState::Migrated: return "migrated";
    }
    return "unknown";
}

inline const char* Name(CorePromotionState state) noexcept
{
    switch (state)
    {
    case CorePromotionState::SingleMachine: return "single_machine";
    case CorePromotionState::PromotionPlanned: return "promotion_planned";
    case CorePromotionState::DedicatedFederationNode: return "dedicated_federation_node";
    }
    return "unknown";
}

inline bool IsPortableNodePath(const std::string& path)
{
    if (path.empty() || path.front() == '/' || path.front() == '~' ||
        path.find('\\') != std::string::npos || path.find(':') != std::string::npos)
        return false;

    std::size_t component_start = 0;
    while (component_start <= path.size())
    {
        const auto component_end = path.find('/', component_start);
        const auto component = path.substr(
            component_start,
            component_end == std::string::npos
                ? std::string::npos
                : component_end - component_start);
        if (component.empty() || component == "." || component == "..")
            return false;
        if (component_end == std::string::npos)
            break;
        component_start = component_end + 1;
    }
    return path.find("/home/") == std::string::npos &&
           path.rfind("home/", 0) != 0;
}

inline bool HasPortableNodeProfiles(
    const std::string& profile_path,
    const std::string& data_dir,
    const std::string& tools_profile,
    const std::string& environment_profile)
{
    return IsPortableNodePath(profile_path) &&
           IsPortableNodePath(data_dir) &&
           IsPortableNodePath(tools_profile) &&
           IsPortableNodePath(environment_profile);
}

inline bool IsPortableNodeIdentity(const std::string& identity)
{
    return !identity.empty() &&
           identity.find_first_of(" /\\:\t\r\n") == std::string::npos;
}

inline bool IsValidNodeConformanceProfile(const NodeConformanceProfile& profile)
{
    const bool known_adapter = profile.adapter == NodeExecutionAdapter::NixosHost ||
                               profile.adapter == NodeExecutionAdapter::NixosVM;
    return known_adapter &&
           !profile.name.empty() &&
           !profile.operating_system.empty() &&
           !profile.os_version.empty() &&
           !profile.substrate.empty() &&
           HasPortableNodeProfiles(
               profile.profile_path,
               profile.data_dir,
               profile.tools_profile,
               profile.environment_profile) &&
           profile.network_none &&
           !profile.authority;
}

inline bool IsValidLocalNodeContract(const LocalNodeContract& contract)
{
    const bool known_kind = contract.kind == LocalNodeKind::Container ||
                            contract.kind == LocalNodeKind::Sandbox ||
                            contract.kind == LocalNodeKind::VM;
    const bool known_migration_state =
        contract.migration_state == WorkspaceMigrationState::Local ||
        contract.migration_state == WorkspaceMigrationState::Prepared ||
        contract.migration_state == WorkspaceMigrationState::MetadataOnly ||
        contract.migration_state == WorkspaceMigrationState::Migrated;
    const bool migration_ready =
        IsPortableNodeIdentity(contract.storage_identity) &&
        ((contract.migration_state == WorkspaceMigrationState::Local &&
          contract.migration_source == "single-machine" &&
          contract.migration_target.empty()) ||
         (contract.migration_state == WorkspaceMigrationState::Prepared &&
          IsPortableNodeIdentity(contract.migration_source) &&
          IsPortableNodeIdentity(contract.migration_target)) ||
         (contract.migration_state == WorkspaceMigrationState::Migrated &&
          IsPortableNodeIdentity(contract.migration_source) &&
          IsPortableNodeIdentity(contract.migration_target)));
    return known_kind &&
           !contract.workspace_slug.empty() &&
           !contract.operating_system.empty() &&
           !contract.os_version.empty() &&
           !contract.substrate.empty() &&
           HasPortableNodeProfiles(
               contract.profile_path,
               contract.data_dir,
               contract.tools_profile,
               contract.environment_profile) &&
           known_migration_state &&
           migration_ready &&
           contract.network_none &&
           !contract.authority;
}

inline const char* HealthName(NodeHealth h)
{
    switch (h)
    {
    case NodeHealth::Unknown: return "unknown";
    case NodeHealth::Healthy: return "healthy";
    case NodeHealth::Degraded: return "degraded";
    case NodeHealth::Offline: return "offline";
    }
    return "unknown";
}

} // namespace sovereign::node
