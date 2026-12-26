#include "provider_bootstrap_gate.hpp"

#include <cassert>
#include <filesystem>
#include <string>

#include <openssl/evp.h>

using namespace sovereign::workspace_runtime;

namespace
{

ProviderDescriptor Descriptor()
{
    ProviderDescriptor descriptor;
    descriptor.provider_id = "sovereign.hybrid.workspace-runtime";
    descriptor.provider_version = "1.0.0";
    descriptor.protocol_version = 1;
    descriptor.supported_substrates = {"container", "sandbox", "vm"};
    descriptor.supported_operations = {
        RuntimeOperation::ProbeProvider, RuntimeOperation::Provision, RuntimeOperation::Start,
        RuntimeOperation::Stop, RuntimeOperation::Restart, RuntimeOperation::Suspend,
        RuntimeOperation::InspectInstance, RuntimeOperation::Destroy};
    descriptor.test_only = false;
    return descriptor;
}

HybridRuntimeSupervisorConfig ValidCatalog()
{
    HybridRuntimeSupervisorConfig config;
    const std::string digest = "sha256:" + std::string(64, 'a');
    config.workspaces.emplace("development", WorkspaceBackendDefinition{
        "development", digest, "registry.example/sovereign/dev@" + digest, {}, 2, 2048, 128});
    return config;
}

} // namespace

int main()
{
    const auto root = std::filesystem::temp_directory_path() / "sovereign-provider-bootstrap-gate-test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    assert(!ec);

    SqliteProviderTrustStore trust((root / "trust.sqlite").string());
    SqliteProviderReceiptReplayGuard replay((root / "replay.sqlite").string());
    assert(trust.Ready() && trust.Durable());
    assert(replay.Ready() && replay.Durable());

    ProviderSigningKeyMaterial material;
    EVP_PKEY_CTX* key_context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    assert(key_context != nullptr);
    EVP_PKEY* raw_key = nullptr;
    assert(EVP_PKEY_keygen_init(key_context) == 1 && EVP_PKEY_keygen(key_context, &raw_key) == 1);
    EVP_PKEY_CTX_free(key_context);
    std::size_t private_size = material.identity.ed25519_private_key.size();
    std::size_t public_size = material.public_key.ed25519_public_key.size();
    assert(EVP_PKEY_get_raw_private_key(raw_key, material.identity.ed25519_private_key.data(), &private_size) == 1);
    assert(EVP_PKEY_get_raw_public_key(raw_key, material.public_key.ed25519_public_key.data(), &public_size) == 1);
    EVP_PKEY_free(raw_key);
    assert(private_size == 32 && public_size == 32);
    unsigned char key_hash[EVP_MAX_MD_SIZE]{};
    unsigned int key_hash_size = 0;
    assert(EVP_Digest(material.public_key.ed25519_public_key.data(), material.public_key.ed25519_public_key.size(),
        key_hash, &key_hash_size, EVP_sha256(), nullptr) == 1 && key_hash_size == 32);
    static constexpr char hex[] = "0123456789abcdef";
    material.identity.key_id = "hybrid-";
    for (unsigned int i = 0; i < 8; ++i)
    {
        material.identity.key_id.push_back(hex[key_hash[i] >> 4]);
        material.identity.key_id.push_back(hex[key_hash[i] & 0x0f]);
    }
    material.public_key.provider_id = "sovereign.hybrid.workspace-runtime";
    material.public_key.key_id = material.identity.key_id;

    const auto descriptor = Descriptor();
    auto catalog = ValidCatalog();

    auto report = HybridRuntimeProviderBootstrapGate::Evaluate(material, descriptor, trust, replay, catalog);
    assert(report.state == ProviderBootstrapState::ProviderKeyNotEnrolled);

    assert(trust.TrustKey(material.public_key));
    assert(trust.PinDescriptor(descriptor, 100));
    report = HybridRuntimeProviderBootstrapGate::Evaluate(material, descriptor, trust, replay, catalog);
    assert(report.Ready());
    assert(report.workspace_count == 1);
    assert(report.key_id == material.identity.key_id);
    assert(report.descriptor_digest == ProviderDescriptorDigest(descriptor));
    assert(report.detail == "prerequisites_qualified_no_provider_activation_performed");

    ProviderSigningKeyMaterial wrong_key;
    wrong_key.identity.key_id = material.identity.key_id;
    wrong_key.public_key = material.public_key;
    wrong_key.public_key.ed25519_public_key[0] ^= 0xff;
    report = HybridRuntimeProviderBootstrapGate::Evaluate(wrong_key, descriptor, trust, replay, catalog);
    assert(report.state == ProviderBootstrapState::CredentialProviderMismatch);

    auto wrong_descriptor = descriptor;
    wrong_descriptor.provider_version = "2.0.0";
    report = HybridRuntimeProviderBootstrapGate::Evaluate(material, wrong_descriptor, trust, replay, catalog);
    assert(report.state == ProviderBootstrapState::ProviderDescriptorMismatch);

    auto empty_catalog = catalog;
    empty_catalog.workspaces.clear();
    report = HybridRuntimeProviderBootstrapGate::Evaluate(material, descriptor, trust, replay, empty_catalog);
    assert(report.state == ProviderBootstrapState::WorkspaceCatalogEmpty);

    auto vm_catalog = catalog;
    vm_catalog.workspaces.clear();
    vm_catalog.workspaces.emplace("infrastructure", WorkspaceBackendDefinition{
        "infrastructure", "sha256:" + std::string(64, 'b'), {}, root / "base.qcow2", 2, 2048, 0});
    report = HybridRuntimeProviderBootstrapGate::Evaluate(material, descriptor, trust, replay, vm_catalog);
    assert(report.state == ProviderBootstrapState::WorkspaceCatalogInvalid);
    assert(report.detail == "guest_process_limit_attestation_missing:infrastructure");

    auto invalid_catalog = catalog;
    invalid_catalog.workspaces.at("development").container_image_reference = "registry.example/latest";
    report = HybridRuntimeProviderBootstrapGate::Evaluate(material, descriptor, trust, replay, invalid_catalog);
    assert(report.state == ProviderBootstrapState::WorkspaceCatalogInvalid);

    std::filesystem::remove_all(root, ec);
    return 0;
}
