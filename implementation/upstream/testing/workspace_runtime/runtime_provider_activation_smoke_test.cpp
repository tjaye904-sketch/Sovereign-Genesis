#include "runtime_provider_activation.hpp"

#include "../../core/workspace_runtime/hybrid_runtime_supervisor.hpp"
#include "../../core/workspace_runtime/provider_bootstrap_gate.hpp"
#include "../../core/workspace_runtime/provider_signing_key_store.hpp"
#include "../../core/workspace_runtime/provider_persistence.hpp"
#include "../../core/workspace_runtime/workspace_runtime_coordinator.hpp"
#include "../../core/workspace_runtime/workspace_runtime_trust_manager.hpp"

#include <cassert>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/evp.h>
#include <openssl/pem.h>

namespace
{
}

int main()
{
    using namespace sovereign;
    using namespace sovereign::workspace_runtime;
    const auto root = std::filesystem::temp_directory_path() /
        ("sovereign-runtime-activation-smoke-" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    assert(!ec);
    const auto old_mask = ::umask(0077);

    const bool run_real_podman_lifecycle =
        std::getenv("SOVEREIGN_RUNTIME_TEST_PODMAN") != nullptr &&
        std::string(std::getenv("SOVEREIGN_RUNTIME_TEST_PODMAN")) == "1";
    const char* configured_data_root = std::getenv("SOVEREIGN_DATA_ROOT");
    if (run_real_podman_lifecycle &&
        (configured_data_root == nullptr || configured_data_root[0] != '/'))
    {
        std::fprintf(stderr,
            "SOVEREIGN_DATA_ROOT must be absolute in real Podman lifecycle mode\\n");
        return 1;
    }

    product::HostConfig config;
    config.data_root = run_real_podman_lifecycle
        ? std::filesystem::path(configured_data_root)
        : root / "data";
    config.source_root = std::filesystem::current_path();
    product::SovereignHost host(config);

    // Transport and parser failures must be rejected before Core is touched.
    daemon::RuntimeProviderActivationResources empty_resources;
    const auto wrong_peer = daemon::HandleRuntimeProviderControlRequest(
        "activate " + std::string(32, 'a') + " " + std::string(32, 'b'),
        ::geteuid() + 1, ::getegid(), host, empty_resources);
    assert(wrong_peer.find("peer_credentials_rejected") != std::string::npos);
    const auto malformed = daemon::HandleRuntimeProviderControlRequest(
        "start " + std::string(32, 'a') + " " + std::string(32, 'b'),
        ::geteuid(), ::getegid(), host, empty_resources);
    assert(malformed.find("unsupported_control_operation") != std::string::npos);

    assert(host.Open());
    const auto owner = host.Identity().BootstrapOwner("Activation Owner", "TestOwnerSecret!9");
    assert(owner.Ok());
    const auto owner_session = host.Identity().Authenticate("Activation Owner", "TestOwnerSecret!9");
    assert(owner_session.Ok());

    const auto credential_dir = root / "credentials";
    const auto runtime_state = config.data_root / "runtime-provider";
    std::filesystem::create_directories(credential_dir, ec);
    std::filesystem::permissions(credential_dir, std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace);

    EVP_PKEY_CTX* key_context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    assert(key_context != nullptr);
    EVP_PKEY* raw_key = nullptr;
    assert(EVP_PKEY_keygen_init(key_context) == 1);
    assert(EVP_PKEY_keygen(key_context, &raw_key) == 1);
    EVP_PKEY_CTX_free(key_context);
    const auto credential_file = credential_dir / "provider-signing-key";
    BIO* output = BIO_new_file(credential_file.c_str(), "wb");
    assert(output != nullptr);
    assert(PEM_write_bio_PrivateKey(output, raw_key, nullptr, nullptr, 0, nullptr, nullptr) == 1);
    BIO_free(output);
    EVP_PKEY_free(raw_key);
    std::filesystem::permissions(credential_file, std::filesystem::perms::owner_read,
        std::filesystem::perm_options::replace);

    const char* configured_digest = std::getenv("SOVEREIGN_RUNTIME_TEST_IMAGE_DIGEST");
    const char* configured_reference = std::getenv("SOVEREIGN_RUNTIME_TEST_IMAGE_REF");
    const std::string digest = configured_digest != nullptr ? configured_digest :
        "sha256:" + std::string(64, 'a');
    const std::string image_reference = configured_reference != nullptr ? configured_reference :
        "registry.example/sovereign/dev@" + digest;
    if (run_real_podman_lifecycle)
    {
        assert(configured_digest != nullptr && configured_reference != nullptr);
        assert(digest.rfind("sha256:", 0) == 0 && digest.size() == 71);
        assert(image_reference.size() > digest.size() &&
            image_reference.compare(image_reference.size() - digest.size(), digest.size(), digest) == 0);
    }
    const auto catalog_path = root / "workspace-catalog.tsv";
    const std::string cpu_limit = run_real_podman_lifecycle ? "1" : "2";
    const std::string memory_limit_mb = run_real_podman_lifecycle ? "512" : "2048";
    const std::string process_limit = run_real_podman_lifecycle ? "64" : "128";
    const std::string storage_limit_gib = run_real_podman_lifecycle ? "1" : "32";
    const std::string original_catalog = "development\tcontainer\t" + digest + "\t" +
        image_reference + "\t" + cpu_limit + "\t" + memory_limit_mb + "\t" + process_limit +
        "\t" + storage_limit_gib + "\n";
    {
        std::ofstream catalog(catalog_path);
        assert(catalog.good());
        catalog << original_catalog;
    }
    std::filesystem::permissions(catalog_path, std::filesystem::perms::owner_read,
        std::filesystem::perm_options::replace);

    const char* previous_credentials = std::getenv("CREDENTIALS_DIRECTORY");
    const std::string previous_credentials_value =
        previous_credentials ? previous_credentials : "";
    const bool had_previous_credentials = previous_credentials != nullptr;
    assert(::setenv("CREDENTIALS_DIRECTORY", credential_dir.c_str(), 1) == 0);

    std::string key_error;
    auto loaded_key = SystemdCredentialProviderKeyStore::LoadFromEnvironment(key_error);
    assert(loaded_key.has_value() && key_error.empty());
    const auto public_key = loaded_key->public_key;
    const auto key_id = loaded_key->identity.key_id;
    loaded_key.reset();

    // The explicit one-shot initializer creates only empty private stores.
    // It is idempotent and does not enroll the provider key or pin its descriptor.
    std::string resources_error;
    assert(daemon::InitializeRuntimeProviderState(config.data_root, resources_error));
    assert(resources_error.empty());
    assert(daemon::InitializeRuntimeProviderState(config.data_root, resources_error));
    assert(std::filesystem::status(runtime_state).permissions() ==
        std::filesystem::perms::owner_all);

    std::string resources_error_unused;
    auto resources = daemon::LoadRuntimeProviderActivationResources(
        config.data_root, catalog_path, resources_error_unused);
    assert(resources.has_value() && resources_error_unused.empty());
    if (run_real_podman_lifecycle)
    {
        const auto& pinned_workspace = resources->backend_config.workspaces.at("development");
        assert(digest == pinned_workspace.image_digest);
        assert(image_reference == pinned_workspace.container_image_reference);
    }
    assert(host.ConfigureWorkspaceRuntimeTrustStore(resources->trust_store));

    const auto startup_preflight = daemon::QualifyRuntimeProviderAtStartup(
        config.data_root, credential_file, catalog_path);
    assert(startup_preflight.ready);
    assert(startup_preflight.state == ProviderBootstrapState::OwnerEnrollmentRequired);

    const auto session_hex = ToHex(owner_session.value.id.bytes);
    const auto decision_from_response = [](const std::string& response) {
        const auto marker = response.find("\"decision_id\":\"");
        assert(marker != std::string::npos);
        const auto begin = marker + std::string("\"decision_id\":\"").size();
        const auto hex = response.substr(begin, 32);
        governance::DecisionId id{};
        assert(FromHex(hex, id.bytes));
        return id;
    };

    const auto provider_info = daemon::HandleRuntimeProviderControlRequest(
        "inspect " + session_hex, ::geteuid(), ::getegid(), host, *resources);
    assert(provider_info.find("\"provider_id\":\"sovereign.hybrid.workspace-runtime\"") != std::string::npos);
    assert(provider_info.find("\"key_id\":\"" + key_id + "\"") != std::string::npos);
    assert(provider_info.find("\"public_key\":\"") != std::string::npos);
    assert(provider_info.find("\"catalog_digest\":\"") != std::string::npos);

    const auto trust_request = daemon::HandleRuntimeProviderControlRequest(
        "trust-request " + session_hex, ::geteuid(), ::getegid(), host, *resources);
    assert(trust_request.find("pending_owner_approval") != std::string::npos);
    const auto trust_decision = decision_from_response(trust_request);
    assert(host.Governance().Approve(owner.value, governance::GovernanceRole::Owner,
        trust_decision, "owner approved test provider key").Ok());
    assert(host.Capabilities().SetLockState("workspace.runtime.trust",
        capability::CapabilityLockState::Unlocked).Ok());
    assert(host.Capabilities().SetEnabled("workspace.runtime.trust", true).Ok());
    const auto trust_apply = daemon::HandleRuntimeProviderControlRequest(
        "trust-apply " + session_hex + " " + ToHex(trust_decision.bytes),
        ::geteuid(), ::getegid(), host, *resources);
    assert(trust_apply.find("\"status\":\"trusted\"") != std::string::npos);

    const auto descriptor = HybridRuntimeProviderDescriptor();
    const auto pin_request = daemon::HandleRuntimeProviderControlRequest(
        "pin-request " + session_hex, ::geteuid(), ::getegid(), host, *resources);
    assert(pin_request.find("pending_owner_approval") != std::string::npos);
    const auto pin_decision = decision_from_response(pin_request);
    assert(host.Governance().Approve(owner.value, governance::GovernanceRole::Owner,
        pin_decision, "owner approved test provider descriptor").Ok());
    const auto pin_apply = daemon::HandleRuntimeProviderControlRequest(
        "pin-apply " + session_hex + " " + ToHex(pin_decision.bytes),
        ::geteuid(), ::getegid(), host, *resources);
    assert(pin_apply.find("\"status\":\"pinned\"") != std::string::npos);

    const auto startup_preflight_after_enrollment = daemon::QualifyRuntimeProviderAtStartup(
        config.data_root, credential_file, catalog_path);
    assert(startup_preflight_after_enrollment.ready);
    assert(startup_preflight_after_enrollment.state == ProviderBootstrapState::Ready);

    assert(host.Capabilities().SetLockState("workspace.runtime.activate",
        capability::CapabilityLockState::Unlocked).Ok());
    assert(host.Capabilities().SetEnabled("workspace.runtime.activate", true).Ok());

    HybridRuntimeSupervisor supervisor(resources->backend_config);
    const auto activation_request = host.RequestWorkspaceRuntimeProviderActivation(
        owner.value, governance::GovernanceRole::Owner, descriptor.provider_id,
        key_id, supervisor.CatalogDigest(), "Activate the test hybrid provider");
    assert(activation_request.Ok());
    assert(host.Governance().Approve(owner.value, governance::GovernanceRole::Owner,
        activation_request.value, "owner approved exact provider activation").Ok());

    const auto request = "activate " + ToHex(owner_session.value.id.bytes) + " " +
        ToHex(activation_request.value.bytes);

    // The daemon must bind approval to the current on-disk catalog, not a stale
    // startup snapshot. A changed catalog cannot consume the Owner decision.
    const std::string changed_digest = "sha256:" + std::string(64, 'b');
    std::filesystem::permissions(catalog_path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);
    {
        std::ofstream catalog(catalog_path, std::ios::trunc);
        assert(catalog.good());
        catalog << "development\tcontainer\t" << changed_digest
                << "\tregistry.example/sovereign/dev@" << changed_digest
                << "\t2\t2048\t128\t32\n";
    }
    std::filesystem::permissions(catalog_path, std::filesystem::perms::owner_read,
        std::filesystem::perm_options::replace);
    const auto stale_approval = daemon::HandleRuntimeProviderControlRequest(
        request, ::geteuid(), ::getegid(), host, *resources);
    assert(stale_approval.find("approved_evidence_mismatch") != std::string::npos);
    assert(!host.WorkspaceRuntimeActive());

    std::filesystem::permissions(catalog_path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);
    {
        std::ofstream catalog(catalog_path, std::ios::trunc);
        assert(catalog.good());
        catalog << original_catalog;
    }
    std::filesystem::permissions(catalog_path, std::filesystem::perms::owner_read,
        std::filesystem::perm_options::replace);
    const auto response = daemon::HandleRuntimeProviderControlRequest(
        request, ::geteuid(), ::getegid(), host, *resources);
    assert(response.find("\"ok\":true") != std::string::npos);
    assert(response.find("\"status\":\"activated\"") != std::string::npos);
    assert(host.WorkspaceRuntimeActive());

    // The first workspace must remain unavailable until its execution
    // manifest, image, package set, and encrypted data-mount gates are pinned.
    const auto preparation_now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    const auto unqualified_execute = host.PrepareWorkspaceRuntimeExecute(
        owner.value, "development", "activation-smoke-task", ".", {"true"}, 5000,
        preparation_now);
    assert(!unqualified_execute.Ok());
    assert(unqualified_execute.error == RuntimeProviderError::UnsupportedOperation);

    if (run_real_podman_lifecycle)
    {
        assert(host.Capabilities().SetLockState("workspace.runtime.manage",
            capability::CapabilityLockState::Unlocked).Ok());
        assert(host.Capabilities().SetEnabled("workspace.runtime.manage", true).Ok());
        assert(host.Capabilities().SetLockState("workspace.runtime.inspect",
            capability::CapabilityLockState::Unlocked).Ok());
        assert(host.Capabilities().SetEnabled("workspace.runtime.inspect", true).Ok());

        const auto current_unix = [] {
            return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        };
        const auto make_context = [&](const std::string& suffix,
            const std::string& instance_id, std::uint64_t generation,
            std::uint64_t request_now) {
            ProviderRequestContext context;
            context.request_id = "podman-" + suffix;
            context.idempotency_key = "podman-idem-" + suffix;
            context.core_nonce = "podman-nonce-" + suffix;
            context.core_host_id = host.CoreHostId();
            context.workspace_id_hex = "0123456789abcdef0123456789abcdef";
            context.workspace_slug = "development";
            context.substrate = "container";
            context.runtime_instance_id = instance_id;
            context.instance_generation = generation;
            context.image_digest = digest;
            context.profile_digest = "sha256:" + std::string(64, 'b');
            context.policy_digest = "sha256:" + std::string(64, 'c');
            const auto& definition = resources->backend_config.workspaces.at("development");
            context.resource_policy_digest = ComputeBackendResourcePolicyDigest(definition, "container");
            context.isolation_policy_digest = ComputeBackendIsolationPolicyDigest("container");
            context.issued_at_unix = request_now;
            context.expires_at_unix = request_now + 30;
            return context;
        };
        const auto dispatch_mutating = [&](const std::string& suffix, const std::string& action,
            RuntimeRequestPayload payload, const std::string& instance_id,
            std::uint64_t generation, RuntimeInstanceState expected_state) {
            const auto request_now = current_unix();
            auto context = make_context(suffix, instance_id, generation, request_now);
            // Bind Owner approval to the same canonical payload digest used at dispatch.
            context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(payload);
            const auto evidence = RuntimeAuthorizationEvidenceRef(context, payload);
            auto decision = host.Governance().RequestDecision(
                owner.value, governance::GovernanceRole::Owner,
                action, "Owner-approved disposable Podman lifecycle test: " + suffix, evidence);
            assert(decision.Ok());
            assert(host.Governance().Approve(owner.value, governance::GovernanceRole::Owner,
                decision.value, "Owner approved isolated VM lifecycle test").Ok());
            const auto result = host.DispatchWorkspaceRuntime(
                owner.value, decision.value, context, std::move(payload), request_now + 5);
            if (!result.Ok()) std::fprintf(stderr, "runtime dispatch %s failed: %s\n", suffix.c_str(), ToString(result.error));
            assert(result.Ok());
            assert(result.receipt.observed_state == expected_state);
            return result;
        };

        auto provision = dispatch_mutating("provision", "workspace.runtime.provision",
            ProvisionRequest{"standard"}, "", 0, RuntimeInstanceState::Created);
        assert(provision.receipt.runtime_instance_id == "sov-development-g1");
        const auto instance_id = provision.receipt.runtime_instance_id;
        auto start = dispatch_mutating("start", "workspace.runtime.start",
            StartRequest{}, instance_id, 1, RuntimeInstanceState::Running);
        assert(start.receipt.instance_generation == 1);

        const auto inspect_now = current_unix();
        auto inspect_context = make_context("inspect-running", instance_id, 1, inspect_now);
        auto inspect = host.DispatchWorkspaceRuntime(owner.value, std::nullopt,
            inspect_context, InspectInstanceRequest{}, inspect_now + 5);
        assert(inspect.Ok() && inspect.receipt.observed_state == RuntimeInstanceState::Running);

        auto stop = dispatch_mutating("stop", "workspace.runtime.stop",
            StopRequest{}, instance_id, 1, RuntimeInstanceState::Stopped);
        auto restart = dispatch_mutating("restart", "workspace.runtime.restart",
            RestartRequest{}, instance_id, 1, RuntimeInstanceState::Running);
        auto stop_before_destroy = dispatch_mutating("stop-before-destroy", "workspace.runtime.stop",
            StopRequest{}, instance_id, 1, RuntimeInstanceState::Stopped);
        auto destroy = dispatch_mutating("destroy", "workspace.runtime.destroy",
            DestroyRequest{"vm-test-retention-decision",
                "sha256:" + std::string(64, 'd')},
            instance_id, 1, RuntimeInstanceState::Destroyed);
        assert(stop.Ok() && restart.Ok() && stop_before_destroy.Ok() && destroy.Ok());
    }

    const auto active_session_id = host.WorkspaceRuntimeSessionId();
    assert(!active_session_id.empty());
    host.Close();
    ProviderSessionRecord shutdown_session;
    assert(resources->trust_store->ResolveSession(active_session_id, shutdown_session));
    assert(shutdown_session.revoked_at_unix != 0);
    resources.reset();
    if (had_previous_credentials)
        assert(::setenv("CREDENTIALS_DIRECTORY", previous_credentials_value.c_str(), 1) == 0);
    else
        ::unsetenv("CREDENTIALS_DIRECTORY");
    ::umask(old_mask);
    std::filesystem::remove_all(root, ec);
    return 0;
}
