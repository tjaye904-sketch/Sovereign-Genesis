#pragma once

// Local product host: opens data roots and wires core product services.
// Not a network API gateway — in-process composition root for v1.

#include "action_executor.hpp"
#include "agent_scheduler.hpp"
#include "api_gateway.hpp"
#include "archive_service.hpp"
#include "audit_log.hpp"
#include "briefing_service.hpp"
#include "../capability/capability_gate.hpp"
#include "../capability/capability_registry.hpp"
#include "../node/node_registry.hpp"
#include "cognitive_service.hpp"
#include "desktop_operator.hpp"
#include "evolution_engine.hpp"
#include "external_gateway.hpp"
#include "domain_profile.hpp"
#include "goals_service.hpp"
#include "governance_service.hpp"
#include "identity_service.hpp"
#include "identity_store_file.hpp"
#include "../identity/owner_face_matcher.hpp"
#include "../identity/owner_face_template_store.hpp"
#include "../identity/owner_face_verification_provider.hpp"
#include "../identity/owner_trusted_device_store.hpp"
#include "../identity/owner_trusted_device_verification_provider.hpp"
#include "memory_engine.hpp"
#include "model_router.hpp"
#include "policy_engine.hpp"
#include "peer_bundle.hpp"
#include "purpose_runtime.hpp"
#include "sync_service.hpp"
#include "workspace_service.hpp"
#include "../workspace_runtime/workspace_runtime_coordinator.hpp"
#include "../workspace_runtime/workspace_runtime_trust_manager.hpp"
#include "../workspace_runtime/provider_session_authority.hpp"
#include "../adapter_registry/adapter_registry.hpp"
#include "../observability/metric_store.hpp"
#include "adapter_dispatch_coordinator.hpp"
#include "execution_reconciliation_service.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sovereign::product
{

struct WorkspaceRuntimeDispatchPreparation
{
    workspace_runtime::RuntimeProviderError error{workspace_runtime::RuntimeProviderError::Unavailable};
    governance::DecisionId decision_id{};
    workspace_runtime::ProviderRequestContext context{};
    workspace_runtime::RuntimeRequestPayload payload{};
    std::string authorization_evidence_ref;
    [[nodiscard]] bool Ok() const noexcept
    {
        return error == workspace_runtime::RuntimeProviderError::Ok;
    }
};

struct HostConfig
{
    std::filesystem::path data_root;
    // Optional source checkout for governed evolution scans; never infer an arbitrary tree.
    std::filesystem::path source_root;
    std::string ollama_base{"http://127.0.0.1:11434"};
    std::string default_model{};
    bool owner_face_verification_enabled{false};
    std::filesystem::path owner_face_template_key_file;
    std::filesystem::path owner_face_yunet_model;
    std::filesystem::path owner_face_sface_model;
    double owner_face_minimum_cosine_similarity{0.45};
    bool owner_face_similarity_threshold_qualified{false};
    // Independent alternative to face verification. The device generates and
    // retains its private key; Sovereign stores only the enrolled public key.
    bool owner_trusted_device_verification_enabled{false};
};

class SovereignHost
{
public:
    explicit SovereignHost(HostConfig config);
    ~SovereignHost();

    // Opens stores under data_root/{identity,governance,memory,workspace,archive,sync}
    bool Open();
    void Close() noexcept;
    bool IsOpen() const noexcept { return open_; }

    audit::AuditLog& Audit() noexcept { return audit_; }
    goals::GoalsService& Goals() noexcept { return goals_; }
    briefing::BriefingService& Briefing() noexcept { return *briefing_; }
    agent::AgentScheduler& Agent() noexcept { return agent_; }
    sync::PeerBundleService& Peer() noexcept { return *peer_; }
    semantic::SemanticStore& Semantic() noexcept { return semantic_; }
    identity::IdentityService& Identity() noexcept { return *identity_; }
    [[nodiscard]] bool OwnerFaceVerificationReady() const noexcept
    { return face_verification_provider_ != nullptr; }
    [[nodiscard]] bool OwnerTrustedDeviceVerificationReady() const noexcept
    { return trusted_device_verification_provider_ != nullptr; }
    governance::GovernanceService& Governance() noexcept { return governance_; }
    policy::PolicyEngine& Policy() noexcept { return policy_; }
    memory::MemoryEngine& Memory() noexcept { return memory_; }
    workspace::WorkspaceService& Workspace() noexcept { return workspace_; }
    archive::ArchiveService& Archive() noexcept { return archive_; }
    sync::SyncService& Sync() noexcept { return sync_; }
    observability::MetricStore& Metrics() noexcept { return *metrics_; }
    const observability::MetricStore& Metrics() const noexcept { return *metrics_; }
    model_router::ModelRouter& Models() noexcept { return *models_; }
    cognitive::CuriosityEngine& Curiosity() noexcept { return *curiosity_; }
    cognitive::EvolutionEngine& Evolution() noexcept { return *evolution_; }
    cognitive::SandboxedEvolutionEngine& SandboxEvolution() noexcept { return *sandbox_evolution_; }
    DesktopOperatorGateway& Desktop() noexcept { return *desktop_; }
    ExternalInterfaceGateway& External() noexcept { return *external_; }
    ApiGatewayService& ApiGateway() noexcept { return *api_gateway_; }
    capability::CapabilityRegistry& Capabilities() noexcept { return capabilities_; }
    capability::CapabilityGate& Gate() noexcept { return *capability_gate_; }
    node::NodeRegistry& Nodes() noexcept { return nodes_; }
    PurposeRuntime& Purpose() noexcept { return purpose_; }
    cognitive::CognitiveService& Cognitive() noexcept { return *cognitive_; }
    executor::ActionExecutor& Executor() noexcept { return *executor_; }
    [[nodiscard]] bool AdapterTrustReady() const noexcept
    { return adapter_trust_store_ && adapter_trust_store_->Ready(); }
    adapter_registry::AdapterTrustManager* AdapterTrust() noexcept
    { return adapter_trust_manager_.get(); }
    const adapter_registry::SqliteAdapterTrustStore* AdapterTrustStore() const noexcept
    { return adapter_trust_store_.get(); }
    bool RegisterAdapterProvider(std::shared_ptr<adapters::AdapterProvider> provider);
    bool UnregisterAdapterProvider(const std::string& adapter_id);
    [[nodiscard]] std::vector<adapter_registry::AdapterDiscoveryCandidate> DiscoverAdapters(
        const adapter_registry::AdapterDiscoveryQuery& query,
        std::uint64_t now_unix_seconds,
        bool allow_test_only = false) const;
    [[nodiscard]] std::expected<std::shared_ptr<adapters::AdapterProvider>, adapters::AdapterError>
    SelectAdapter(
        const adapter_registry::AdapterDiscoveryQuery& query,
        std::uint64_t now_unix_seconds,
        bool allow_test_only = false) const;

    [[nodiscard]] cognitive::StepExecutionReceipt DispatchAdapterStep(
        const cognitive::ExecutionSequence& sequence,
        const governance::DecisionId& owner_decision,
        const cognitive::OrchestrationStep& step,
        const cognitive::CapabilityAuthorizationProvider& authorization,
        cognitive::ExecutionReplayLedger& replay_ledger) const;
    // Produces the StepExecutor accepted by NativeInteractionEngine::ExecuteApproved.
    // The host must outlive the executor; authorization and replay ledger must
    // remain alive for the complete approved execution.
    [[nodiscard]] ExecutionReconciliationPreparation PrepareExecutionReconciliation(
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        const cognitive::ExecutionReplayLedger& ledger,
        const ExecutionReconciliationEvidenceInspector& inspector) const;
    [[nodiscard]] ExecutionReconciliationError ReconcileExecution(
        const sovereign::PrincipalId& owner,
        const governance::DecisionId& owner_decision,
        const cognitive::ExecutionLedgerKey& key,
        std::size_t step_index,
        cognitive::ExecutionReplayLedger& ledger,
        const ExecutionReconciliationEvidenceInspector& inspector) const;
    [[nodiscard]] cognitive::StepExecutor CreateAdapterStepExecutor(
        cognitive::ExecutionSequence sequence,
        governance::DecisionId owner_decision,
        const cognitive::CapabilityAuthorizationProvider& authorization,
        cognitive::ExecutionReplayLedger& replay_ledger) const;

    // Optional runtime-provider injection. Provider/session/trust are supplied
    // by the Core bootstrap after owner-controlled enrollment; no backend is
    // selected or activated by opening the host.
    bool ConfigureWorkspaceRuntimeTrustStore(
        std::shared_ptr<workspace_runtime::ProviderTrustRegistry> trust_store,
        workspace_runtime::ReceiptVerificationPolicy verification_policy = {});
    governance::Result<governance::DecisionId> RequestWorkspaceRuntimeProviderActivation(
        const ::sovereign::PrincipalId& requester,
        governance::GovernanceRole requester_role,
        const std::string& provider_id,
        const std::string& key_id,
        const std::string& catalog_digest,
        const std::string& summary);
    workspace_runtime::RuntimeProviderError AuthorizeWorkspaceRuntimeProviderActivation(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& key_id,
        const std::string& descriptor_digest,
        const std::string& catalog_digest,
        std::uint64_t now_unix);
    workspace_runtime::RuntimeProviderError AbortWorkspaceRuntimeProviderActivation(
        const ::sovereign::SessionId& owner_session,
        const std::string& reason);
    bool ConfigureWorkspaceRuntime(
        std::shared_ptr<workspace_runtime::WorkspaceRuntimeProvider> provider,
        std::shared_ptr<workspace_runtime::ProviderReceiptReplayGuard> replay_guard,
        std::uint64_t now_unix,
        std::uint64_t session_ttl_seconds = 300,
        workspace_runtime::ReceiptVerificationPolicy verification_policy = {});
    [[nodiscard]] bool WorkspaceRuntimeActive() const noexcept { return runtime_coordinator_ != nullptr; }
    [[nodiscard]] const std::string& WorkspaceRuntimeSessionId() const noexcept { return runtime_session_id_; }
    workspace_runtime::RuntimeProviderError PinWorkspaceRuntimeProviderDescriptor(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const workspace_runtime::ProviderDescriptor& descriptor,
        std::uint64_t now_unix);
    workspace_runtime::RuntimeProviderError ReplaceWorkspaceRuntimeProviderDescriptor(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& expected_current_digest,
        const workspace_runtime::ProviderDescriptor& replacement,
        std::uint64_t now_unix);
    workspace_runtime::RuntimeProviderError RevokeWorkspaceRuntimeProviderDescriptor(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& expected_current_digest,
        std::uint64_t now_unix);
    workspace_runtime::RuntimeProviderError RevokeWorkspaceRuntimeSession(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& session_id,
        std::uint64_t now_unix);
    workspace_runtime::RuntimeProviderError TrustWorkspaceRuntimeProviderKey(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const workspace_runtime::ProviderPublicKey& key,
        std::uint64_t now_unix);
    workspace_runtime::RuntimeProviderError RotateWorkspaceRuntimeProviderKey(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& old_key_id,
        const workspace_runtime::ProviderPublicKey& replacement,
        std::uint64_t now_unix);
    workspace_runtime::RuntimeProviderError RevokeWorkspaceRuntimeProviderKey(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& provider_id,
        const std::string& key_id,
        std::uint64_t now_unix);
    WorkspaceRuntimeDispatchPreparation PrepareWorkspaceRuntimeExecute(
        const ::sovereign::PrincipalId& actor,
        const std::string& workspace_slug,
        const std::string& task_id,
        const std::string& working_directory_relative,
        const std::vector<std::string>& arguments,
        std::uint32_t timeout_ms,
        std::uint64_t now_unix_seconds);

    workspace_runtime::RuntimeDispatchResult DispatchWorkspaceRuntime(
        const ::sovereign::PrincipalId& actor,
        std::optional<governance::DecisionId> owner_decision,
        workspace_runtime::ProviderRequestContext context,
        workspace_runtime::RuntimeRequestPayload payload,
        std::uint64_t now_unix);

    const std::filesystem::path& DataRoot() const noexcept { return config_.data_root; }
    const std::string& CoreHostId() const noexcept { return core_host_id_; }
    const std::string& DefaultModel() const noexcept { return config_.default_model; }
    const std::string& OllamaBase() const noexcept { return config_.ollama_base; }

private:
    HostConfig config_;
    std::string core_host_id_;
    audit::AuditLog audit_;
    goals::GoalsService goals_;
    agent::AgentScheduler agent_;
    semantic::SemanticStore semantic_;
    std::unique_ptr<briefing::BriefingService> briefing_;
    std::unique_ptr<sync::PeerBundleService> peer_;
    identity::FileIdentityStore identity_store_;
    std::unique_ptr<identity::SystemdCredentialFaceTemplateKeyProvider> face_template_key_provider_;
    std::unique_ptr<identity::OwnerFaceTemplateStore> face_template_store_;
    std::unique_ptr<identity::OpenCvOwnerFaceMatcher> face_matcher_;
    std::unique_ptr<identity::LocalOwnerFaceVerificationProvider> face_verification_provider_;
    std::unique_ptr<identity::OwnerTrustedDeviceStore> trusted_device_store_;
    std::unique_ptr<identity::LocalOwnerTrustedDeviceVerificationProvider>
        trusted_device_verification_provider_;
    std::unique_ptr<identity::IdentityService> identity_;
    governance::GovernanceService governance_;
    policy::PolicyEngine policy_;
    memory::MemoryEngine memory_;
    workspace::WorkspaceService workspace_;
    archive::ArchiveService archive_;
    sync::SyncService sync_;
    std::shared_ptr<observability::MetricStore> metrics_{
        std::make_shared<observability::MetricStore>()};
    std::unique_ptr<model_router::ModelRouter> models_;
    std::unique_ptr<cognitive::CuriosityEngine> curiosity_;
    std::unique_ptr<cognitive::EvolutionEngine> evolution_;
    std::unique_ptr<cognitive::SandboxedEvolutionEngine> sandbox_evolution_;
    std::unique_ptr<DesktopOperatorGateway> desktop_;
    std::unique_ptr<ExternalInterfaceGateway> external_;
    std::unique_ptr<ApiGatewayService> api_gateway_;
    capability::CapabilityRegistry capabilities_{};
    std::unique_ptr<capability::CapabilityGate> capability_gate_;
    node::NodeRegistry nodes_{};
    PurposeRuntime purpose_{};
    std::unique_ptr<cognitive::CognitiveService> cognitive_;
    std::unique_ptr<executor::ActionExecutor> executor_;
    std::shared_ptr<workspace_runtime::WorkspaceRuntimeProvider> runtime_provider_;
    std::shared_ptr<workspace_runtime::ProviderTrustRegistry> runtime_trust_store_;
    std::shared_ptr<workspace_runtime::ProviderReceiptReplayGuard> runtime_replay_guard_;
    std::unique_ptr<workspace_runtime::WorkspaceRuntimeTrustManager> runtime_trust_manager_;
    std::shared_ptr<adapter_registry::SqliteAdapterTrustStore> adapter_trust_store_;
    std::unique_ptr<adapter_registry::AdapterTrustManager> adapter_trust_manager_;
    adapter_registry::AdapterProviderCatalog adapter_provider_catalog_;
    std::unique_ptr<adapter_registry::AdapterDiscoveryService> adapter_discovery_;
    std::unique_ptr<AdapterDispatchCoordinator> adapter_dispatch_;
    std::unique_ptr<ExecutionReconciliationService> execution_reconciliation_;
    std::unique_ptr<workspace_runtime::WorkspaceRuntimeCoordinator> runtime_coordinator_;
    struct PendingRuntimeActivation
    {
        std::string provider_id;
        std::string key_id;
        std::string descriptor_digest;
        std::string catalog_digest;
        std::uint64_t expires_at_unix{0};
    };
    std::optional<PendingRuntimeActivation> pending_runtime_activation_;
    std::string runtime_session_id_;
    int restore_lock_fd_{-1};
    bool open_{false};
};

} // namespace sovereign::product
