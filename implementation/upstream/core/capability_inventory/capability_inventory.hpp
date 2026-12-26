#pragma once

#include "../adapter_registry/adapter_registry.hpp"
#include "../capability/capability_registry.hpp"
#include "../workspace/workspace_service.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace sovereign::capability_inventory
{

enum class EntryKind : std::uint8_t
{
    NativeCapability,
    WorkspaceBlueprint,
    WorkspaceFunction,
    WorkspaceInstance,
    Adapter,
    AdapterOperation,
};

enum class EntryStatus : std::uint8_t
{
    Available,
    Disabled,
    Locked,
    Planned,
    OwnerGated,
    RuntimeUnavailable,
    ServiceOnly,
    Alias,
    Unqualified,
    Untrusted,
    Suspended,
    Revoked,
    Expired,
    Degraded,
    Offline,
    Unknown,
};

struct Entry
{
    std::string id;
    std::string display_name;
    std::string description;
    EntryKind kind{EntryKind::NativeCapability};
    EntryStatus status{EntryStatus::Unknown};

    std::string source_id;
    std::string source_version;
    std::string provenance_ref;
    std::string scope_id;
    std::string workspace_id;
    std::string entrypoint;
    std::string capability_requirement;
    std::string permission;
    std::string status_detail;

    bool enabled{false};
    bool owner_session_required{false};
    bool owner_decision_required{false};
    bool runtime_provider_required{false};
    bool model_required{false};
    bool external_effects_possible{false};
    bool owner_secret_required{false};
    bool owner_approval_required{false};
    bool idempotent{false};

    std::size_t operation_count{0};
    std::size_t scope_count{0};
    std::uint64_t trust_generation{0};
    std::uint64_t observed_at_unix_seconds{0};
    std::vector<std::string> related_ids;
};

struct Warning
{
    std::string source_id;
    std::string code;
};

struct Snapshot
{
    std::uint64_t observed_at_unix_seconds{0};
    bool complete{false};
    std::vector<Entry> entries;
    std::vector<Warning> warnings;
};

struct Sources
{
    const capability::CapabilityRegistry& native_capabilities;
    const workspace::WorkspaceService& workspaces;
    const adapter_registry::AdapterProviderCatalog& adapter_providers;
    const adapters::AdapterTrustRegistry* adapter_trust{nullptr};
};

// Read-only projection over existing Core registries. It never enrolls trust,
// changes capability state, dispatches adapters, or starts workspace runtimes.
class CapabilityInventoryService
{
public:
    [[nodiscard]] static Snapshot Build(
        const Sources& sources,
        std::uint64_t now_unix_seconds);
};

[[nodiscard]] const char* EntryKindName(EntryKind value) noexcept;
[[nodiscard]] const char* EntryStatusName(EntryStatus value) noexcept;

} // namespace sovereign::capability_inventory
