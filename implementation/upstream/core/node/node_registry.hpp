#pragma once

#include "node_types.hpp"
#include "host_resources.hpp"
#include "host_identity.hpp"
#include "secure_random.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sovereign::node
{

// L2.1 registry + L2.2 heartbeat + L2.3 workspace bind + L2.4 capability projection
class NodeRegistry
{
public:
    explicit NodeRegistry(
        common::SecureRandomBytesProvider random_bytes_provider = nullptr,
        std::shared_ptr<const platform::HostResourceProvider> host_resource_provider = nullptr,
        std::shared_ptr<const platform::HostIdentityProvider> host_identity_provider = nullptr);
    NodeError Open(const std::filesystem::path& data_root);
    void Close() noexcept;

    Result<NodeId> RegisterLocal(const std::string& name);
    Result<std::size_t> EnsureSixteenLocalNodes();
    Result<NodeId> RegisterPeer(const std::string& name, const std::string& endpoint);
    Result<NodeRecord> Get(const NodeId& id) const;
    Result<NodeRecord> FindByName(const std::string& name) const;
    Result<std::vector<NodeRecord>> List() const;

    Result<NodeId> RegisterCandidate(const std::string& name, const std::string& endpoint);
    std::vector<DiscoveredCandidate> DiscoverCandidates(const std::vector<std::string>& targets = {});

    // L2.2
    // Only an authenticated runtime provider may report non-unknown health.
    // Until one is registered, this API accepts only an explicit reset to Unknown.
    Result<void> Heartbeat(const NodeId& id, NodeHealth health = NodeHealth::Unknown);
    Result<void> MarkStale(std::uint64_t max_age_seconds);

    // L2.3
    Result<void> BindWorkspace(const NodeId& id, const std::string& workspace_name);
    Result<void> UnbindWorkspace(const NodeId& id);
    Result<std::vector<NodeRecord>> ListByWorkspace(const std::string& workspace_name) const;

    // L2.4
    Result<void> SetCapabilities(const NodeId& id, const std::vector<std::string>& caps);
    Result<void> SetLocalNodeContract(const NodeId& id, const LocalNodeContract& contract);
    Result<LocalNodeContract> GetLocalNodeContract(const NodeId& id) const;
    Result<void> PrepareWorkspaceMigration(
        const std::string& workspace, const std::string& target_node);
    Result<void> CompleteWorkspaceMigration(
        const std::string& workspace, const std::string& target_node);
    Result<CorePromotionMetadata> GetCorePromotionMetadata() const;
    Result<void> PlanCorePromotion(const std::string& target_node);
    Result<void> CompleteCorePromotion(const std::string& target_node);
    Result<bool> NodeHasCapability(const NodeId& id, const std::string& cap_id) const;
    Result<PlanRouteDecision> RouteWorkspaceAction(const std::string& workspace_name, const std::string& action, const std::string& required_cap_id) const;
    Result<NodeExecutionReport> ExecuteOnBoundNode(const std::string& workspace_name, const std::string& action, const std::string& required_cap_id, const std::string& payload);
    FleetSummary GetFleetSummary() const;
    Result<NodeId> ReplaceWorkspaceNode(const std::string& workspace_name, const std::string& new_node_name, const std::string& endpoint = "");

    // L2.5 — append-only lifecycle events under data_root/node/events.dat
    Result<void> AppendEvent(const std::string& kind, const std::string& detail);
    Result<std::vector<std::string>> RecentEvents(std::size_t limit = 20) const;

    static std::string IdHex(const NodeId& id);
    static bool IdFromHex(const std::string& hex, NodeId& out);

private:
    NodeError Load();
    NodeError Save() const;
    Result<NodeId> NewId() const;
    static std::uint64_t Now();

    mutable std::mutex mutex_;
    bool open_{false};
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
    std::shared_ptr<const platform::HostResourceProvider> host_resource_provider_;
    std::shared_ptr<const platform::HostIdentityProvider> host_identity_provider_;
    std::filesystem::path dir_;
    std::vector<NodeRecord> nodes_;
    std::vector<std::string> events_;
    CorePromotionMetadata core_promotion_{};
};

} // namespace sovereign::node
