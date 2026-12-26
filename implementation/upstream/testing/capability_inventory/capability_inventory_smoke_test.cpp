#include "capability_inventory.hpp"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace sovereign::capability_inventory;

namespace
{

class FakeTrustRegistry final : public sovereign::adapters::AdapterTrustRegistry
{
public:
    std::vector<sovereign::adapters::AdapterTrustRecord> records;

    std::expected<sovereign::adapters::AdapterTrustRecord, sovereign::adapters::AdapterError>
    Resolve(const std::string& adapter_id) const override
    {
        const auto it = std::find_if(records.begin(), records.end(),
            [&adapter_id](const auto& record) { return record.adapter_id == adapter_id; });
        if (it == records.end())
            return std::unexpected(sovereign::adapters::AdapterError{
                sovereign::adapters::AdapterErrorCode::Untrusted,
                sovereign::adapters::AdapterDispatchState::NotDispatched,
                false,
                "trust record not found"});
        return *it;
    }

    std::expected<std::vector<sovereign::adapters::AdapterTrustRecord>,
        sovereign::adapters::AdapterError> List() const override
    {
        return records;
    }
};

class FakeAdapterProvider final : public sovereign::adapters::AdapterProvider
{
public:
    sovereign::adapters::AdapterDescriptor descriptor;
    sovereign::adapters::AdapterHealthReport health;
    mutable std::size_t invoke_count{0};

    sovereign::adapters::AdapterKind Kind() const noexcept override
    {
        return descriptor.kind;
    }

    sovereign::adapters::AdapterDescriptor Describe() const override
    {
        return descriptor;
    }

    sovereign::adapters::AdapterHealthReport Health() const override
    {
        return health;
    }

    sovereign::adapters::AdapterResult Invoke(
        const sovereign::adapters::AdapterOperationRequest&) override
    {
        ++invoke_count;
        return std::unexpected(sovereign::adapters::AdapterError{
            sovereign::adapters::AdapterErrorCode::ProviderFailure,
            sovereign::adapters::AdapterDispatchState::NotDispatched,
            false,
            "inventory must never invoke providers"});
    }
};

sovereign::adapters::AdapterDescriptor MakeDescriptor(const std::string& id)
{
    using namespace sovereign::adapters;
    AdapterDescriptor descriptor;
    descriptor.adapter_id = id;
    descriptor.kind = AdapterKind::HostPlatform;
    descriptor.version.implementation_version = "1.0.0";
    descriptor.expires_at_unix_seconds = 9000;
    descriptor.operations.push_back(AdapterOperationContract{
        "inspect", AdapterPermission::Execute, true, false, "inspect"});
    descriptor.scopes.push_back(AdapterScope{
        "owner", "", "host", "host-test", "execute"});
    descriptor.evidence.push_back(AdapterEvidence{
        "evidence:descriptor", std::string(64, 'a'), "synthetic-test", 1900});
    return descriptor;
}

sovereign::adapters::AdapterTrustRecord MakeTrust(
    const sovereign::adapters::AdapterDescriptor& descriptor)
{
    using namespace sovereign::adapters;
    AdapterTrustRecord trust;
    trust.adapter_id = descriptor.adapter_id;
    trust.descriptor_sha256 = ComputeAdapterDescriptorSha256(descriptor);
    trust.generation = 2;
    trust.trust_reference = ComputeAdapterTrustReference(
        trust.adapter_id, trust.generation, trust.descriptor_sha256);
    trust.revocation = AdapterRevocationState::Active;
    trust.expires_at_unix_seconds = 9000;
    trust.owner_decision_ref = "owner-decision:synthetic";
    trust.enrolled_at_unix_seconds = 1000;
    trust.updated_at_unix_seconds = 1500;
    return trust;
}

const Entry* FindEntry(const Snapshot& snapshot, const std::string& id)
{
    const auto it = std::find_if(snapshot.entries.begin(), snapshot.entries.end(),
        [&id](const Entry& entry) { return entry.id == id; });
    return it == snapshot.entries.end() ? nullptr : &*it;
}

} // namespace

int main()
{
    const auto root = std::filesystem::temp_directory_path() /
        "sovereign-capability-inventory-smoke";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    sovereign::capability::CapabilityRegistry capabilities;
    assert(capabilities.Open(root) == sovereign::capability::CapabilityError::Ok);
    assert(capabilities.SeedDefaults().Ok());
    assert(capabilities.SetEnabled("host.camera", false).Ok());
    assert(capabilities.SetLockState(
        "host.camera", sovereign::capability::CapabilityLockState::Locked).Ok());

    sovereign::workspace::WorkspaceService workspaces;
    assert(workspaces.Open(root / "workspaces") == sovereign::workspace::WorkspaceError::Ok);
    const auto created = workspaces.Create("Inventory workspace", "development");
    assert(created.Ok());

    sovereign::adapter_registry::AdapterProviderCatalog providers;
    auto trusted_provider = std::make_shared<FakeAdapterProvider>();
    trusted_provider->descriptor = MakeDescriptor("test.adapter");
    trusted_provider->health.state = sovereign::adapters::AdapterHealthState::Healthy;
    trusted_provider->health.observed_at_unix_seconds = 1900;
    trusted_provider->health.evidence.push_back(sovereign::adapters::AdapterEvidence{
        "evidence:health", std::string(64, 'b'), "synthetic-health", 1900});
    assert(providers.Register(trusted_provider));

    auto untrusted_provider = std::make_shared<FakeAdapterProvider>();
    untrusted_provider->descriptor = MakeDescriptor("untrusted.adapter");
    untrusted_provider->health = trusted_provider->health;
    assert(providers.Register(untrusted_provider));

    auto degraded_provider = std::make_shared<FakeAdapterProvider>();
    degraded_provider->descriptor = MakeDescriptor("degraded.adapter");
    degraded_provider->health = trusted_provider->health;
    degraded_provider->health.state = sovereign::adapters::AdapterHealthState::Degraded;
    assert(providers.Register(degraded_provider));

    auto invalid_provider = std::make_shared<FakeAdapterProvider>();
    invalid_provider->descriptor = MakeDescriptor("invalid.adapter");
    invalid_provider->descriptor.operations.front().operation_id = "Bad Operation";
    invalid_provider->health = trusted_provider->health;
    assert(providers.Register(invalid_provider));

    FakeTrustRegistry trust;
    trust.records.push_back(MakeTrust(trusted_provider->descriptor));
    trust.records.push_back(MakeTrust(degraded_provider->descriptor));
    sovereign::adapters::AdapterTrustRecord offline_trust;
    offline_trust.adapter_id = "offline.adapter";
    offline_trust.descriptor_sha256 = std::string(64, 'c');
    offline_trust.trust_reference = sovereign::adapters::ComputeAdapterTrustReference(
        offline_trust.adapter_id, 1, offline_trust.descriptor_sha256);
    offline_trust.generation = 1;
    offline_trust.revocation = sovereign::adapters::AdapterRevocationState::Active;
    offline_trust.expires_at_unix_seconds = 9000;
    offline_trust.owner_decision_ref = "owner-decision:offline";
    offline_trust.enrolled_at_unix_seconds = 1000;
    offline_trust.updated_at_unix_seconds = 1500;
    trust.records.push_back(offline_trust);

    const Sources sources{capabilities, workspaces, providers, &trust};
    const auto snapshot = CapabilityInventoryService::Build(sources, 2000);
    assert(snapshot.complete);
    assert(snapshot.warnings.empty());
    assert(snapshot.observed_at_unix_seconds == 2000);
    assert(std::count_if(snapshot.entries.begin(), snapshot.entries.end(),
        [](const Entry& entry) { return entry.kind == EntryKind::WorkspaceFunction; }) > 0);

    const auto* camera = FindEntry(snapshot, "capability.native.host.camera");
    assert(camera != nullptr);
    assert(camera->kind == EntryKind::NativeCapability);
    assert(camera->status == EntryStatus::Locked);
    assert(!camera->enabled);

    const auto workspace_instance = std::find_if(
        snapshot.entries.begin(), snapshot.entries.end(),
        [](const Entry& entry) { return entry.kind == EntryKind::WorkspaceInstance; });
    assert(workspace_instance != snapshot.entries.end());
    assert(workspace_instance->enabled);

    const auto blueprint = std::find_if(
        snapshot.entries.begin(), snapshot.entries.end(),
        [](const Entry& entry) { return entry.kind == EntryKind::WorkspaceBlueprint; });
    assert(blueprint != snapshot.entries.end());
    assert(blueprint->status == EntryStatus::Planned);

    const auto function = std::find_if(
        snapshot.entries.begin(), snapshot.entries.end(),
        [](const Entry& entry) { return entry.kind == EntryKind::WorkspaceFunction; });
    assert(function != snapshot.entries.end());
    assert(!function->provenance_ref.empty());

    const auto* adapter = FindEntry(snapshot, "adapter.test.adapter");
    assert(adapter != nullptr);
    assert(adapter->status == EntryStatus::Available);
    assert(adapter->trust_generation == 2);
    assert(adapter->operation_count == 1);

    const auto* operation = FindEntry(snapshot, "adapter.test.adapter.inspect");
    assert(operation != nullptr);
    assert(operation->kind == EntryKind::AdapterOperation);
    assert(operation->status == EntryStatus::OwnerGated);
    assert(operation->owner_approval_required);
    assert(!operation->enabled);

    const auto* untrusted = FindEntry(snapshot, "adapter.untrusted.adapter");
    assert(untrusted != nullptr);
    assert(untrusted->status == EntryStatus::Untrusted);
    const auto* degraded = FindEntry(snapshot, "adapter.degraded.adapter");
    assert(degraded != nullptr);
    assert(degraded->status == EntryStatus::Degraded);
    const auto* invalid = FindEntry(snapshot, "adapter.invalid.adapter");
    assert(invalid != nullptr);
    assert(invalid->status == EntryStatus::Untrusted);
    const auto* escaped_operation =
        FindEntry(snapshot, "adapter.invalid.adapter.x426164204F7065726174696F6E");
    assert(escaped_operation != nullptr);
    assert(escaped_operation->display_name == "Bad Operation");
    const auto* offline = FindEntry(snapshot, "adapter.offline.adapter");
    assert(offline != nullptr);
    assert(offline->status == EntryStatus::Offline);

    assert(std::count_if(snapshot.entries.begin(), snapshot.entries.end(),
        [](const Entry& entry) {
            return entry.kind == EntryKind::WorkspaceFunction &&
                entry.status == EntryStatus::OwnerGated;
        }) > 0);

    assert(trusted_provider->invoke_count == 0);
    assert(untrusted_provider->invoke_count == 0);
    assert(degraded_provider->invoke_count == 0);
    assert(invalid_provider->invoke_count == 0);
    const auto current_workspaces = workspaces.List();
    assert(current_workspaces.Ok() && current_workspaces.value.size() == 1);

    const Sources without_trust{capabilities, workspaces, providers, nullptr};
    const auto partial = CapabilityInventoryService::Build(without_trust, 2000);
    assert(!partial.complete);
    assert(!partial.warnings.empty());
    const auto* untrusted_without_store = FindEntry(partial, "adapter.test.adapter");
    assert(untrusted_without_store != nullptr);
    assert(untrusted_without_store->status == EntryStatus::Untrusted);

    assert(std::is_sorted(snapshot.entries.begin(), snapshot.entries.end(),
        [](const Entry& left, const Entry& right) {
            if (left.kind != right.kind)
                return left.kind < right.kind;
            return left.id < right.id;
        }));

    workspaces.Close();
    capabilities.Close();
    std::filesystem::remove_all(root, ec);
    return 0;
}
