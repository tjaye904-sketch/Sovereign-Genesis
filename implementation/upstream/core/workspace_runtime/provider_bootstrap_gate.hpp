#pragma once

#include "hybrid_runtime_supervisor.hpp"
#include "provider_persistence.hpp"
#include "provider_signing_key_store.hpp"

#include <cstddef>
#include <string>

namespace sovereign::workspace_runtime
{

enum class ProviderBootstrapState
{
    Ready,
    OwnerEnrollmentRequired,
    TrustStoreNotDurable,
    ReplayGuardNotDurable,
    CredentialProviderMismatch,
    ProviderKeyNotEnrolled,
    ProviderKeyMismatch,
    ProviderDescriptorNotPinned,
    ProviderDescriptorMismatch,
    WorkspaceCatalogEmpty,
    WorkspaceCatalogInvalid
};

struct ProviderBootstrapReport
{
    ProviderBootstrapState state{ProviderBootstrapState::WorkspaceCatalogInvalid};
    std::string provider_id;
    std::string key_id;
    std::string descriptor_digest;
    std::size_t workspace_count{0};
    std::string detail;

    [[nodiscard]] bool Ready() const noexcept { return state == ProviderBootstrapState::Ready; }
};

// Read-only qualification gate. It never enrolls keys, pins descriptors, creates
// sessions, provisions workspaces, or activates a provider.
class HybridRuntimeProviderBootstrapGate
{
public:
    [[nodiscard]] static ProviderBootstrapReport Evaluate(
        const ProviderSigningKeyMaterial& key_material,
        const ProviderDescriptor& advertised_descriptor,
        const ProviderTrustRegistry& trust_store,
        const ProviderReceiptReplayGuard& replay_guard,
        const HybridRuntimeSupervisorConfig& backend_config);
};

} // namespace sovereign::workspace_runtime
