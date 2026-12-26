#pragma once

#include "workspace_runtime_provider.hpp"
#include "../platform/process_provider.hpp"
#include "../platform/workspace_storage_security.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace sovereign::workspace_runtime
{

struct WorkspaceBackendDefinition
{
    std::string workspace_slug;
    std::string image_digest;
    // Podman requires an immutable image reference ending in @sha256:<digest>.
    std::string container_image_reference;
    // KVM requires a locally pinned qcow2 base image whose SHA-256 equals image_digest.
    std::filesystem::path vm_base_image;
    std::uint16_t cpu_limit{1};
    std::uint32_t memory_limit_mb{512};
    // KVM currently requires 0: the guest image must enforce its own process cap.
    std::uint16_t process_limit{64};
    // Dedicated encrypted workspace data volume capacity; enforced by the host mount.
    std::uint32_t storage_limit_gib{8};
};

std::string ComputeBackendResourcePolicyDigest(
    const WorkspaceBackendDefinition& definition, const std::string& substrate);
std::string ComputeBackendIsolationPolicyDigest(const std::string& substrate);

struct HybridRuntimeSupervisorConfig
{
    std::filesystem::path data_root;
    // Production requires a dedicated LUKS2 mount with the catalogued capacity.
    bool require_workspace_data_mounts{false};
    std::string podman_binary{"podman"};
    std::string virsh_binary{"virsh"};
    std::string qemu_img_binary{"qemu-img"};
    std::string libvirt_uri{"qemu:///session"};
    std::map<std::string, WorkspaceBackendDefinition> workspaces;
    std::chrono::milliseconds command_timeout{30000};
};

struct BackendExecutionResult
{
    RuntimeProviderError error{RuntimeProviderError::Unavailable};
    RuntimeOutcome outcome{RuntimeOutcome::Unknown};
    RuntimeInstanceState state{RuntimeInstanceState::Unknown};
    ProviderHealthState provider_health{ProviderHealthState::Unknown};
    std::string runtime_instance_id;
    std::string detail_code;
    std::string stdout_data;
    std::string observed_resource_policy_digest;
    std::string observed_isolation_policy_digest;
    int exit_status{-1};
    BackendExecutionResult() = default;
    BackendExecutionResult(RuntimeProviderError error_value, RuntimeOutcome outcome_value,
        RuntimeInstanceState state_value, ProviderHealthState health_value,
        std::string instance_value = {}, std::string detail_value = {},
        std::string output_value = {}, int exit_value = -1)
        : error(error_value), outcome(outcome_value), state(state_value),
          provider_health(health_value), runtime_instance_id(std::move(instance_value)),
          detail_code(std::move(detail_value)), stdout_data(std::move(output_value)), exit_status(exit_value) {}
    [[nodiscard]] bool Ok() const noexcept { return error == RuntimeProviderError::Ok; }
};

using RuntimeCommandRunner = std::function<platform::ProcessResult(
    const std::vector<std::string>&, const platform::ProcessOptions&)>;

// Core-internal substrate router. It is intentionally not a public authorization
// boundary: callers must reach it through the authenticated Core coordinator.
// It never invokes a shell and refuses unknown substrates or unqualified images.
struct ProviderSigningIdentity
{
    std::string key_id;
    std::array<std::uint8_t, 32> ed25519_private_key{};
    ProviderSigningIdentity() = default;
    ~ProviderSigningIdentity();
    ProviderSigningIdentity(const ProviderSigningIdentity&) = delete;
    ProviderSigningIdentity& operator=(const ProviderSigningIdentity&) = delete;
    ProviderSigningIdentity(ProviderSigningIdentity&& other) noexcept;
    ProviderSigningIdentity& operator=(ProviderSigningIdentity&& other) noexcept;
};

class HybridRuntimeSupervisor
{
public:
    explicit HybridRuntimeSupervisor(
        HybridRuntimeSupervisorConfig config,
        RuntimeCommandRunner runner = {},
        std::shared_ptr<const sovereign::platform::WorkspaceStorageSecurityProvider>
            storage_security_provider = {});

    [[nodiscard]] BackendExecutionResult Execute(const RuntimeOperationRequest& request) const;
    [[nodiscard]] static bool IsSupportedSubstrate(const std::string& substrate) noexcept;
    [[nodiscard]] static std::string ComputeRuntimeInstanceId(const std::string& workspace_slug, std::uint64_t generation);
    [[nodiscard]] RuntimeProviderError DescribeWorkspaceBackend(
        const std::string& workspace_slug, const std::string& substrate,
        WorkspaceRuntimeBackendInfo& info) const;
    [[nodiscard]] std::string CatalogDigest() const;

private:
    [[nodiscard]] BackendExecutionResult ExecutePodman(const RuntimeOperationRequest& request) const;
    [[nodiscard]] BackendExecutionResult ExecuteKvm(const RuntimeOperationRequest& request) const;
    [[nodiscard]] BackendExecutionResult Run(
        const std::vector<std::string>& argv,
        bool capture_stdout = false,
        const std::string& stdin_data = {},
        std::chrono::milliseconds timeout_override = std::chrono::milliseconds::zero(),
        std::size_t max_stdout_bytes = 1024 * 1024,
        bool allow_nonzero_exit = false) const;
    [[nodiscard]] bool AttestPodmanPolicy(const std::string& instance,
        const std::filesystem::path& data_path, const WorkspaceBackendDefinition& definition,
        std::string& observed) const;
    [[nodiscard]] bool AttestKvmPolicy(const std::string& instance,
        const std::filesystem::path& overlay_path, const WorkspaceBackendDefinition& definition,
        std::string& observed) const;

    HybridRuntimeSupervisorConfig config_;
    RuntimeCommandRunner runner_;
    std::shared_ptr<const sovereign::platform::WorkspaceStorageSecurityProvider> storage_security_provider_;
};

[[nodiscard]] ProviderDescriptor HybridRuntimeProviderDescriptor();

// Signed provider adapter around the hybrid supervisor. The private key is
// injected by the Core bootstrap from a separately protected provider key store.
class HybridWorkspaceRuntimeProvider final : public WorkspaceRuntimeProvider
{
public:
    HybridWorkspaceRuntimeProvider(
        HybridRuntimeSupervisor supervisor, ProviderSigningIdentity&& identity);
    ~HybridWorkspaceRuntimeProvider() override;
    HybridWorkspaceRuntimeProvider(const HybridWorkspaceRuntimeProvider&) = delete;
    HybridWorkspaceRuntimeProvider& operator=(const HybridWorkspaceRuntimeProvider&) = delete;

    [[nodiscard]] ProviderDescriptor InspectProvider() const override;
    [[nodiscard]] std::string ActivationSigningKeyId() const override { return identity_.key_id; }
    [[nodiscard]] std::string ActivationCatalogDigest() const override { return supervisor_.CatalogDigest(); }
    [[nodiscard]] RuntimeProviderError DescribeWorkspaceBackend(
        const std::string& workspace_slug, const std::string& substrate,
        WorkspaceRuntimeBackendInfo& info) const override
    {
        return supervisor_.DescribeWorkspaceBackend(workspace_slug, substrate, info);
    }
    ProviderHandshakeResponse Handshake(const ProviderHandshakeChallenge& challenge) override;
    ProviderCallResult Submit(
        const ProviderSession& session, const RuntimeOperationRequest& request) override;

private:
    [[nodiscard]] bool Sign(const std::string& message, std::array<std::uint8_t, 64>& signature) const;
    HybridRuntimeSupervisor supervisor_;
    ProviderSigningIdentity identity_;
    std::atomic<std::uint64_t> sequence_{0};
};

} // namespace sovereign::workspace_runtime
