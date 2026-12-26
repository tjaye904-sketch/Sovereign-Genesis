#pragma once

#include "../../core/workspace_runtime/provider_bootstrap_gate.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace sovereign::daemon
{

struct RuntimeProviderActivationResources
{
    std::shared_ptr<workspace_runtime::SqliteProviderTrustStore> trust_store;
    std::shared_ptr<workspace_runtime::SqliteProviderReceiptReplayGuard> replay_guard;
    workspace_runtime::HybridRuntimeSupervisorConfig backend_config;
    std::filesystem::path catalog_path;
};

struct RuntimeProviderBootstrapResult
{
    bool ready{false};
    workspace_runtime::ProviderBootstrapState state{
        workspace_runtime::ProviderBootstrapState::WorkspaceCatalogInvalid};
    std::string detail;
    std::size_t workspace_count{0};
};

// Explicit one-shot initialization creates only empty private durable stores.
// It never enrolls trust, pins a descriptor, creates a session, or activates.
[[nodiscard]] bool InitializeRuntimeProviderState(
    const std::filesystem::path& data_root,
    std::string& error);

// Read-only startup qualification. It can admit the control plane for Owner
// enrollment while keeping provider activation blocked until trust and pinning.
[[nodiscard]] bool ReloadRuntimeProviderCatalog(
    const std::filesystem::path& catalog_path,
    workspace_runtime::HybridRuntimeSupervisorConfig& config,
    std::string& error);

[[nodiscard]] std::optional<RuntimeProviderActivationResources>
LoadRuntimeProviderActivationResources(
    const std::filesystem::path& data_root,
    const std::filesystem::path& catalog_path,
    std::string& error);

[[nodiscard]] RuntimeProviderBootstrapResult QualifyRuntimeProviderAtStartup(
    const std::filesystem::path& data_root,
    const std::filesystem::path& credential_path,
    const std::filesystem::path& catalog_path);

} // namespace sovereign::daemon
