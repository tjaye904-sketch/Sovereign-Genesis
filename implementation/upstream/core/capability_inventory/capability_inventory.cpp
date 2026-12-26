#include "capability_inventory.hpp"

#include "../workspace/workspace_blueprints.hpp"
#include "../workspace/workspace_function_catalog.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace sovereign::capability_inventory
{
namespace
{

EntryStatus FunctionStatus(workspace::WorkspaceFunctionStatus status) noexcept
{
    switch (status)
    {
    case workspace::WorkspaceFunctionStatus::Implemented: return EntryStatus::Available;
    case workspace::WorkspaceFunctionStatus::PlanOnly: return EntryStatus::Planned;
    case workspace::WorkspaceFunctionStatus::OwnerGated: return EntryStatus::OwnerGated;
    case workspace::WorkspaceFunctionStatus::RuntimeUnavailable: return EntryStatus::RuntimeUnavailable;
    case workspace::WorkspaceFunctionStatus::ServiceOnly: return EntryStatus::ServiceOnly;
    case workspace::WorkspaceFunctionStatus::Alias: return EntryStatus::Alias;
    case workspace::WorkspaceFunctionStatus::Unqualified: return EntryStatus::Unqualified;
    }
    return EntryStatus::Unknown;
}

EntryStatus TrustStatus(
    const adapters::AdapterTrustRecord& trust,
    std::uint64_t now_unix_seconds) noexcept
{
    if (trust.revocation == adapters::AdapterRevocationState::Revoked)
        return EntryStatus::Revoked;
    if (trust.revocation == adapters::AdapterRevocationState::Suspended)
        return EntryStatus::Suspended;
    if (trust.revocation == adapters::AdapterRevocationState::Expired ||
        (trust.expires_at_unix_seconds != 0 &&
            trust.expires_at_unix_seconds <= now_unix_seconds))
        return EntryStatus::Expired;
    if (trust.revocation != adapters::AdapterRevocationState::Active)
        return EntryStatus::Unqualified;
    return EntryStatus::Offline;
}

EntryStatus ProviderStatus(
    const adapters::AdapterDescriptor& descriptor,
    const adapters::AdapterHealthReport& health,
    adapters::AdapterKind reported_kind,
    const adapters::AdapterTrustRecord* trust,
    std::uint64_t now_unix_seconds,
    std::string& detail)
{
    if (trust == nullptr)
    {
        detail = "adapter_trust_record_missing";
        return EntryStatus::Untrusted;
    }

    const auto trust_status = TrustStatus(*trust, now_unix_seconds);
    if (trust_status != EntryStatus::Offline)
    {
        detail = EntryStatusName(trust_status);
        return trust_status;
    }

    if (now_unix_seconds == 0)
    {
        detail = "observation_time_unavailable";
        return EntryStatus::Unqualified;
    }

    const auto conformance = adapters::ValidateAdapterConformance(
        descriptor, health, reported_kind, *trust, now_unix_seconds, false);
    if (!conformance.conformant)
    {
        const bool health_only_failure = conformance.errors.size() == 1 &&
            conformance.errors.front().code == adapters::AdapterErrorCode::Unavailable;
        if (health_only_failure)
        {
            switch (health.state)
            {
            case adapters::AdapterHealthState::Degraded:
                detail = "trusted_degraded";
                return EntryStatus::Degraded;
            case adapters::AdapterHealthState::Offline:
                detail = "trusted_offline";
                return EntryStatus::Offline;
            case adapters::AdapterHealthState::Unknown:
                detail = "trusted_health_unknown";
                return EntryStatus::Unknown;
            case adapters::AdapterHealthState::Healthy:
                break;
            }
        }
        detail = conformance.errors.empty()
            ? "adapter_conformance_failed"
            : adapters::ToString(conformance.errors.front().code);
        return EntryStatus::Unqualified;
    }

    switch (health.state)
    {
    case adapters::AdapterHealthState::Healthy:
        detail = "trusted_healthy";
        return EntryStatus::Available;
    case adapters::AdapterHealthState::Degraded:
        detail = "trusted_degraded";
        return EntryStatus::Degraded;
    case adapters::AdapterHealthState::Offline:
        detail = "trusted_offline";
        return EntryStatus::Offline;
    case adapters::AdapterHealthState::Unknown:
        detail = "trusted_health_unknown";
        return EntryStatus::Unknown;
    }
    detail = "adapter_health_invalid";
    return EntryStatus::Unknown;
}

std::string WorkspaceIdHex(const workspace::WorkspaceId& id)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(id.bytes.size() * 2);
    for (const auto byte : id.bytes)
    {
        result.push_back(digits[(byte >> 4) & 0x0f]);
        result.push_back(digits[byte & 0x0f]);
    }
    return result;
}

bool ValidInventoryId(const std::string& value) noexcept
{
    if (value.empty() || value.size() > 128 ||
        value.front() < 'a' || value.front() > 'z')
        return false;
    for (const unsigned char c : value)
    {
        if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') &&
            c != '.' && c != '_' && c != '-')
            return false;
    }
    return true;
}

std::string SafeInventoryComponent(const std::string& value)
{
    if (ValidInventoryId(value))
        return value;
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string encoded = "x";
    encoded.reserve(1 + value.size() * 2);
    for (const unsigned char c : value)
    {
        encoded.push_back(digits[(c >> 4) & 0x0f]);
        encoded.push_back(digits[c & 0x0f]);
    }
    return encoded;
}

void AddWarning(Snapshot& snapshot, const char* source, const char* code)
{
    snapshot.warnings.push_back(Warning{source, code});
}

} // namespace

const char* EntryKindName(EntryKind value) noexcept
{
    switch (value)
    {
    case EntryKind::NativeCapability: return "native_capability";
    case EntryKind::WorkspaceBlueprint: return "workspace_blueprint";
    case EntryKind::WorkspaceFunction: return "workspace_function";
    case EntryKind::WorkspaceInstance: return "workspace_instance";
    case EntryKind::Adapter: return "adapter";
    case EntryKind::AdapterOperation: return "adapter_operation";
    }
    return "invalid";
}

const char* EntryStatusName(EntryStatus value) noexcept
{
    switch (value)
    {
    case EntryStatus::Available: return "available";
    case EntryStatus::Disabled: return "disabled";
    case EntryStatus::Locked: return "locked";
    case EntryStatus::Planned: return "planned";
    case EntryStatus::OwnerGated: return "owner_gated";
    case EntryStatus::RuntimeUnavailable: return "runtime_unavailable";
    case EntryStatus::ServiceOnly: return "service_only";
    case EntryStatus::Alias: return "alias";
    case EntryStatus::Unqualified: return "unqualified";
    case EntryStatus::Untrusted: return "untrusted";
    case EntryStatus::Suspended: return "suspended";
    case EntryStatus::Revoked: return "revoked";
    case EntryStatus::Expired: return "expired";
    case EntryStatus::Degraded: return "degraded";
    case EntryStatus::Offline: return "offline";
    case EntryStatus::Unknown: return "unknown";
    }
    return "invalid";
}

Snapshot CapabilityInventoryService::Build(
    const Sources& sources,
    std::uint64_t now_unix_seconds)
{
    Snapshot snapshot;
    snapshot.observed_at_unix_seconds = now_unix_seconds;
    if (now_unix_seconds == 0)
        AddWarning(snapshot, "inventory", "observation_time_unavailable");

    const auto native = sources.native_capabilities.List();
    if (!native.Ok())
    {
        AddWarning(snapshot, "capability.registry", "list_failed");
    }
    else
    {
        for (const auto& capability : native.value)
        {
            Entry entry;
            entry.id = "capability.native." + capability.id;
            entry.display_name = capability.id;
            entry.description = capability.description;
            entry.kind = EntryKind::NativeCapability;
            entry.status = capability.lock_state == capability::CapabilityLockState::Locked
                ? EntryStatus::Locked
                : (capability.enabled ? EntryStatus::Available : EntryStatus::Disabled);
            entry.source_id = "capability.registry";
            entry.source_version = "registry-v1";
            entry.provenance_ref = "capability.registry:" + capability.id;
            entry.scope_id = capability.id;
            entry.enabled = capability.enabled &&
                capability.lock_state == capability::CapabilityLockState::Unlocked;
            snapshot.entries.push_back(std::move(entry));
        }
    }

    for (const auto& blueprint : workspace::StagedBlueprints())
    {
        Entry entry;
        entry.id = "workspace.blueprint." + blueprint.slug;
        entry.display_name = blueprint.title;
        entry.description = blueprint.mission;
        entry.kind = EntryKind::WorkspaceBlueprint;
        entry.status = EntryStatus::Planned;
        entry.source_id = "workspace.blueprint.catalog";
        entry.source_version = "catalog-v1";
        entry.provenance_ref = "builtin:workspace-blueprints";
        entry.scope_id = blueprint.slug;
        entry.workspace_id = blueprint.slug;
        entry.status_detail = blueprint.maturity;
        entry.related_ids = blueprint.capabilities;
        entry.related_ids.insert(
            entry.related_ids.end(), blueprint.functions.begin(), blueprint.functions.end());
        entry.enabled = false;
        snapshot.entries.push_back(std::move(entry));
    }

    for (const auto& function : workspace::WorkspaceFunctionContracts())
    {
        Entry entry;
        entry.id = "workspace.function." + function.id;
        entry.display_name = function.id;
        entry.description = function.description;
        entry.kind = EntryKind::WorkspaceFunction;
        entry.status = FunctionStatus(function.status);
        if (entry.status == EntryStatus::Available &&
            (function.owner_session_required || function.owner_decision_required ||
                function.owner_secret_required))
            entry.status = EntryStatus::OwnerGated;
        entry.source_id = "workspace.function.catalog";
        entry.source_version = "catalog-v1";
        entry.provenance_ref = "builtin:workspace-function-contracts";
        entry.scope_id = function.id;
        entry.entrypoint = function.entrypoint;
        entry.capability_requirement = function.capability_requirement;
        entry.owner_session_required = function.owner_session_required;
        entry.owner_decision_required = function.owner_decision_required;
        entry.runtime_provider_required = function.runtime_provider_required;
        entry.model_required = function.model_required;
        entry.external_effects_possible = function.external_effects_possible;
        entry.owner_secret_required = function.owner_secret_required;
        entry.enabled = entry.status == EntryStatus::Available;
        entry.status_detail = EntryStatusName(entry.status);
        snapshot.entries.push_back(std::move(entry));
    }

    const auto workspaces = sources.workspaces.List();
    if (!workspaces.Ok())
    {
        AddWarning(snapshot, "workspace.service", "list_failed");
    }
    else
    {
        for (const auto& workspace : workspaces.value)
        {
            const auto workspace_id = WorkspaceIdHex(workspace.id);
            Entry entry;
            entry.id = "workspace.instance." + workspace_id;
            entry.display_name = workspace.name;
            entry.description = workspace.kind;
            entry.kind = EntryKind::WorkspaceInstance;
            entry.status = workspace.status == workspace::WorkspaceStatus::Active
                ? EntryStatus::Available
                : EntryStatus::Disabled;
            entry.source_id = "workspace.service";
            entry.source_version = "service-v1";
            entry.provenance_ref = "workspace.service:" + workspace_id;
            entry.scope_id = workspace_id;
            entry.workspace_id = workspace_id;
            entry.entrypoint = workspace::Name(workspace.interaction_mode);
            entry.status_detail = workspace::WorkspaceService::StatusName(workspace.status);
            entry.enabled = workspace.status == workspace::WorkspaceStatus::Active;
            snapshot.entries.push_back(std::move(entry));
        }
    }

    std::map<std::string, adapters::AdapterTrustRecord> trust_by_id;
    bool trust_list_ready = false;
    if (sources.adapter_trust == nullptr)
    {
        AddWarning(snapshot, "adapter.trust", "trust_registry_unavailable");
    }
    else
    {
        const auto trust_records = sources.adapter_trust->List();
        if (!trust_records)
        {
            AddWarning(snapshot, "adapter.trust", "list_failed");
        }
        else
        {
            trust_list_ready = true;
            for (const auto& trust : *trust_records)
                trust_by_id.insert_or_assign(trust.adapter_id, trust);
        }
    }

    std::set<std::string> observed_adapters;
    const auto provider_snapshot = sources.adapter_providers.Snapshot();
    for (const auto& provider : provider_snapshot)
    {
        if (!provider)
        {
            AddWarning(snapshot, "adapter.provider", "null_provider");
            continue;
        }

        adapters::AdapterDescriptor descriptor;
        adapters::AdapterHealthReport health;
        try
        {
            descriptor = provider->Describe();
            health = provider->Health();
        }
        catch (...)
        {
            AddWarning(snapshot, "adapter.provider", "describe_or_health_threw");
            continue;
        }

        if (!ValidInventoryId(descriptor.adapter_id))
        {
            AddWarning(snapshot, "adapter.provider", "descriptor_id_invalid");
            continue;
        }
        observed_adapters.insert(descriptor.adapter_id);
        const auto trust_it = trust_by_id.find(descriptor.adapter_id);
        const auto* trust = trust_it == trust_by_id.end() ? nullptr : &trust_it->second;
        const auto descriptor_validation =
            adapters::ValidateAdapterDescriptor(descriptor, now_unix_seconds);

        std::string status_detail;
        EntryStatus status = EntryStatus::Unqualified;
        if (trust == nullptr)
        {
            status = EntryStatus::Untrusted;
            status_detail = "adapter_trust_record_missing";
        }
        else
        {
            const auto trust_status = TrustStatus(*trust, now_unix_seconds);
            if (trust_status != EntryStatus::Offline)
            {
                status = trust_status;
                status_detail = EntryStatusName(status);
            }
            else if (descriptor_validation.code == adapters::AdapterErrorCode::Expired)
            {
                status = EntryStatus::Expired;
                status_detail = "adapter_descriptor_expired";
            }
            else if (!descriptor_validation.Ok())
            {
                status = EntryStatus::Unqualified;
                status_detail = adapters::ToString(descriptor_validation.code);
            }
            else
            {
                status = ProviderStatus(
                    descriptor, health, provider->Kind(), trust, now_unix_seconds, status_detail);
            }
        }

        Entry adapter_entry;
        adapter_entry.id = "adapter." + descriptor.adapter_id;
        adapter_entry.display_name = descriptor.adapter_id;
        adapter_entry.description = "Replaceable Core adapter provider";
        adapter_entry.kind = EntryKind::Adapter;
        adapter_entry.status = status;
        adapter_entry.source_id = "adapter.provider.catalog";
        adapter_entry.source_version = descriptor.version.implementation_version;
        adapter_entry.entrypoint = adapters::ToString(descriptor.kind);
        adapter_entry.provenance_ref = trust == nullptr
            ? "adapter.provider:" + descriptor.adapter_id
            : "adapter.trust:" + descriptor.adapter_id + ":" +
                std::to_string(trust->generation) + ":" + trust->descriptor_sha256;
        adapter_entry.scope_id = descriptor.adapter_id;
        adapter_entry.status_detail = status_detail;
        adapter_entry.enabled = status == EntryStatus::Available;
        adapter_entry.operation_count = descriptor.operations.size();
        adapter_entry.scope_count = descriptor.scopes.size();
        adapter_entry.trust_generation = trust == nullptr ? 0 : trust->generation;
        adapter_entry.observed_at_unix_seconds = health.observed_at_unix_seconds;
        snapshot.entries.push_back(std::move(adapter_entry));

        for (const auto& operation : descriptor.operations)
        {
            Entry operation_entry;
            operation_entry.id = "adapter." + descriptor.adapter_id + "." +
                SafeInventoryComponent(operation.operation_id);
            operation_entry.display_name = operation.operation_id;
            operation_entry.description = "Adapter operation contract";
            operation_entry.kind = EntryKind::AdapterOperation;
            operation_entry.status = status == EntryStatus::Available &&
                    operation.owner_approval_required
                ? EntryStatus::OwnerGated
                : status;
            operation_entry.source_id = "adapter.provider.catalog";
            operation_entry.source_version = descriptor.version.implementation_version;
            operation_entry.provenance_ref = trust == nullptr
                ? "adapter.provider:" + descriptor.adapter_id
                : "adapter.trust:" + descriptor.adapter_id + ":" +
                    std::to_string(trust->generation) + ":" + trust->descriptor_sha256;
            operation_entry.scope_id = descriptor.adapter_id;
            operation_entry.entrypoint = operation.operation_id;
            operation_entry.permission = adapters::ToString(operation.permission);
            operation_entry.owner_approval_required = operation.owner_approval_required;
            operation_entry.idempotent = operation.idempotent;
            operation_entry.status_detail = operation.owner_approval_required &&
                    status == EntryStatus::Available
                ? "owner_approval_required"
                : status_detail;
            operation_entry.enabled = status == EntryStatus::Available &&
                !operation.owner_approval_required;
            operation_entry.trust_generation = trust == nullptr ? 0 : trust->generation;
            operation_entry.observed_at_unix_seconds = health.observed_at_unix_seconds;
            snapshot.entries.push_back(std::move(operation_entry));
        }
    }

    for (const auto& [adapter_id, trust] : trust_by_id)
    {
        if (observed_adapters.contains(adapter_id))
            continue;
        Entry entry;
        entry.id = "adapter." + adapter_id;
        entry.display_name = adapter_id;
        entry.description = "Trusted adapter provider is not registered in this process";
        entry.kind = EntryKind::Adapter;
        entry.status = TrustStatus(trust, now_unix_seconds);
        entry.source_id = "adapter.trust.registry";
        entry.source_version = "trust-registry-v1";
        entry.provenance_ref = "adapter.trust:" + adapter_id + ":" +
            std::to_string(trust.generation) + ":" + trust.descriptor_sha256;
        entry.scope_id = adapter_id;
        entry.status_detail = "provider_not_registered";
        entry.trust_generation = trust.generation;
        entry.enabled = false;
        snapshot.entries.push_back(std::move(entry));
    }

    if (!trust_list_ready && !provider_snapshot.empty())
    {
        // Provider entries are still visible as untrusted, but the snapshot is partial.
        snapshot.complete = false;
    }

    std::sort(snapshot.entries.begin(), snapshot.entries.end(),
        [](const Entry& left, const Entry& right) {
            if (left.kind != right.kind)
                return left.kind < right.kind;
            return left.id < right.id;
        });
    snapshot.complete = snapshot.warnings.empty();
    return snapshot;
}

} // namespace sovereign::capability_inventory
