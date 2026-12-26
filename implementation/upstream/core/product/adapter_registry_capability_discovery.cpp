#include "adapter_registry_capability_discovery.hpp"

#include "sovereign_host.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <utility>

namespace sovereign::product
{
namespace
{
using cognitive::CapabilityAvailability;
using cognitive::CapabilityCandidate;
using cognitive::OperationRequirement;
using adapters::AdapterKind;

std::optional<AdapterKind> KindForCapability(const std::string& capability_id)
{
    if (capability_id.starts_with("host."))
        return AdapterKind::HostPlatform;
    if (capability_id.starts_with("application."))
        return AdapterKind::Application;
    if (capability_id.starts_with("workspace."))
        return AdapterKind::WorkspaceRuntime;
    if (capability_id.starts_with("hardware.") || capability_id.starts_with("service."))
        return AdapterKind::HardwareService;
    return std::nullopt;
}

std::uint64_t NowUnixSeconds()
{
    return static_cast<std::uint64_t>(std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::now()));
}

bool SameTrustedProvider(
    const adapter_registry::AdapterDiscoveryCandidate& left,
    const adapter_registry::AdapterDiscoveryCandidate& right)
{
    return left.eligible && right.eligible &&
        left.descriptor.adapter_id == right.descriptor.adapter_id &&
        adapters::ComputeAdapterDescriptorSha256(left.descriptor) ==
            adapters::ComputeAdapterDescriptorSha256(right.descriptor) &&
        left.trust.descriptor_sha256 == right.trust.descriptor_sha256 &&
        left.trust.generation == right.trust.generation &&
        left.trust.trust_reference == right.trust.trust_reference;
}

} // namespace

AdapterRegistryCapabilityDiscoveryProvider::AdapterRegistryCapabilityDiscoveryProvider(
    const SovereignHost& host,
    PrincipalId requester,
    bool allow_test_only)
    : host_(host), requester_(requester), allow_test_only_(allow_test_only)
{
}

std::vector<CapabilityCandidate>
AdapterRegistryCapabilityDiscoveryProvider::Discover(
    const OperationRequirement& requirement) const
{
    const auto kind = KindForCapability(requirement.capability_id);
    if (!kind || IsNil(requester_) || requirement.workspace_scope.empty() ||
        requirement.operation_id.empty() || requirement.resource_scopes.empty())
        return {};

    const auto now = NowUnixSeconds();
    if (now == 0)
        return {};

    const auto principal_id = ToHex(requester_.bytes);
    std::vector<adapter_registry::AdapterDiscoveryCandidate> first_scope;
    try
    {
        const auto& first = requirement.resource_scopes.front();
        adapter_registry::AdapterDiscoveryQuery query;
        query.kind = *kind;
        query.scope = {
            principal_id,
            requirement.workspace_scope,
            first.resource_type,
            first.resource_id,
            first.access_scope};
        query.operation_id = requirement.operation_id;
        first_scope = host_.DiscoverAdapters(query, now, allow_test_only_);
    }
    catch (...)
    {
        return {};
    }

    std::vector<CapabilityCandidate> result;
    for (const auto& candidate : first_scope)
    {
        if (!candidate.eligible || !candidate.provider ||
            candidate.descriptor.adapter_id.empty() ||
            candidate.trust.trust_reference.empty() ||
            candidate.trust.generation == 0)
            continue;

        const auto descriptor_digest =
            adapters::ComputeAdapterDescriptorSha256(candidate.descriptor);
        if (candidate.descriptor.kind != *kind ||
            candidate.trust.descriptor_sha256 != descriptor_digest)
            continue;

        bool all_scopes_match = true;
        for (std::size_t index = 1; index < requirement.resource_scopes.size(); ++index)
        {
            const auto& scope = requirement.resource_scopes[index];
            adapter_registry::AdapterDiscoveryQuery query;
            query.kind = *kind;
            query.scope = {
                principal_id,
                requirement.workspace_scope,
                scope.resource_type,
                scope.resource_id,
                scope.access_scope};
            query.operation_id = requirement.operation_id;

            std::vector<adapter_registry::AdapterDiscoveryCandidate> scoped;
            try
            {
                scoped = host_.DiscoverAdapters(query, now, allow_test_only_);
            }
            catch (...)
            {
                all_scopes_match = false;
                break;
            }

            const auto same = std::find_if(
                scoped.begin(), scoped.end(),
                [&](const auto& other) { return SameTrustedProvider(candidate, other); });
            if (same == scoped.end())
            {
                all_scopes_match = false;
                break;
            }
        }

        if (!all_scopes_match)
            continue;

        CapabilityCandidate mapped;
        mapped.candidate_id = "adapter:" + candidate.descriptor.adapter_id +
            ":g" + std::to_string(candidate.trust.generation) + ":" + descriptor_digest;
        mapped.provider_id = candidate.descriptor.adapter_id;
        mapped.capability_id = requirement.capability_id;
        mapped.operation_id = requirement.operation_id;
        mapped.workspace_scope = requirement.workspace_scope;
        mapped.resource_scopes = requirement.resource_scopes;
        mapped.availability = CapabilityAvailability::Available;
        mapped.provenance = "adapter-registry://core/" +
            candidate.descriptor.adapter_id + "/generation/" +
            std::to_string(candidate.trust.generation);
        mapped.evidence_refs.push_back(candidate.trust.trust_reference);
        for (const auto& evidence : candidate.descriptor.evidence)
            if (!evidence.reference.empty())
                mapped.evidence_refs.push_back(evidence.reference);
        for (const auto& evidence : candidate.health.evidence)
            if (!evidence.reference.empty())
                mapped.evidence_refs.push_back(evidence.reference);
        std::sort(mapped.evidence_refs.begin(), mapped.evidence_refs.end());
        mapped.evidence_refs.erase(
            std::unique(mapped.evidence_refs.begin(), mapped.evidence_refs.end()),
            mapped.evidence_refs.end());
        mapped.constraints = "Core-owned adapter registry; exact requester/workspace/resource scope; " +
            std::to_string(candidate.descriptor.version.contract_major) + "." +
            std::to_string(candidate.descriptor.version.contract_minor) +
            "; trust-generation=" + std::to_string(candidate.trust.generation);
        result.push_back(std::move(mapped));
    }

    std::sort(result.begin(), result.end(),
        [](const CapabilityCandidate& left, const CapabilityCandidate& right) {
            return left.candidate_id < right.candidate_id;
        });
    return result;
}

} // namespace sovereign::product
