#include "provider_bootstrap_gate.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <sstream>
#include <iomanip>

#include <openssl/crypto.h>
#include <openssl/evp.h>

namespace sovereign::workspace_runtime
{
namespace
{

constexpr std::string_view kProviderId = "sovereign.hybrid.workspace-runtime";

ProviderBootstrapReport Failure(ProviderBootstrapState state, std::string detail)
{
    ProviderBootstrapReport report;
    report.state = state;
    report.provider_id = std::string(kProviderId);
    report.detail = std::move(detail);
    return report;
}

std::string DerivedKeyId(const std::array<std::uint8_t, 32>& public_key)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(public_key.data(), public_key.size(), digest.data(), &digest_size,
            EVP_sha256(), nullptr) != 1 || digest_size != 32)
        return {};
    static constexpr char hex[] = "0123456789abcdef";
    std::string id = "hybrid-";
    for (unsigned int i = 0; i < 8; ++i)
    {
        id.push_back(hex[digest[i] >> 4]);
        id.push_back(hex[digest[i] & 0x0f]);
    }
    return id;
}

bool CredentialMatchesPublicKey(const ProviderSigningKeyMaterial& material)
{
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr,
        material.identity.ed25519_private_key.data(), material.identity.ed25519_private_key.size());
    if (key == nullptr)
        return false;
    std::array<std::uint8_t, 32> derived{};
    std::size_t size = derived.size();
    const bool ok = EVP_PKEY_get_raw_public_key(key, derived.data(), &size) == 1 &&
        size == derived.size() &&
        CRYPTO_memcmp(derived.data(), material.public_key.ed25519_public_key.data(), derived.size()) == 0 &&
        material.identity.key_id == DerivedKeyId(derived);
    EVP_PKEY_free(key);
    OPENSSL_cleanse(derived.data(), derived.size());
    return ok;
}

bool IsDigest(const std::string& value)
{
    return value.size() == 71 && value.compare(0, 7, "sha256:") == 0 &&
        std::all_of(value.begin() + 7, value.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        });
}

bool IsSafeSlug(const std::string& value)
{
    return !value.empty() && value.size() <= 48 &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        });
}

bool ValidContainerDefinition(const std::string& map_key, const WorkspaceBackendDefinition& definition)
{
    if (!IsSafeSlug(map_key) || definition.workspace_slug != map_key ||
        !IsDigest(definition.image_digest) || definition.cpu_limit == 0 ||
        definition.memory_limit_mb == 0 || definition.process_limit == 0 ||
        !definition.vm_base_image.empty())
        return false;
    const auto suffix = "@" + definition.image_digest;
    return definition.container_image_reference.size() > suffix.size() &&
        definition.container_image_reference.ends_with(suffix) &&
        definition.container_image_reference.find_first_of(" \t\r\n") == std::string::npos;
}

} // namespace

ProviderBootstrapReport HybridRuntimeProviderBootstrapGate::Evaluate(
    const ProviderSigningKeyMaterial& key_material,
    const ProviderDescriptor& advertised_descriptor,
    const ProviderTrustRegistry& trust_store,
    const ProviderReceiptReplayGuard& replay_guard,
    const HybridRuntimeSupervisorConfig& backend_config)
{
    ProviderBootstrapReport report;
    report.provider_id = std::string(kProviderId);

    if (!trust_store.Durable())
        return Failure(ProviderBootstrapState::TrustStoreNotDurable, "durable_provider_trust_store_required");
    if (!replay_guard.Durable())
        return Failure(ProviderBootstrapState::ReplayGuardNotDurable, "durable_receipt_replay_guard_required");

    if (key_material.public_key.provider_id != kProviderId ||
        key_material.identity.key_id.empty() ||
        key_material.identity.key_id != key_material.public_key.key_id ||
        key_material.identity.key_id != DerivedKeyId(key_material.public_key.ed25519_public_key) ||
        !CredentialMatchesPublicKey(key_material))
        return Failure(ProviderBootstrapState::CredentialProviderMismatch, "credential_identity_provider_or_key_id_mismatch");

    ProviderPublicKey enrolled_key;
    if (!trust_store.Resolve(std::string(kProviderId), key_material.identity.key_id, enrolled_key))
        return Failure(ProviderBootstrapState::ProviderKeyNotEnrolled, "provider_public_key_not_owner_enrolled");
    if (enrolled_key.provider_id != kProviderId || enrolled_key.key_id != key_material.public_key.key_id ||
        CRYPTO_memcmp(enrolled_key.ed25519_public_key.data(),
            key_material.public_key.ed25519_public_key.data(),
            key_material.public_key.ed25519_public_key.size()) != 0)
        return Failure(ProviderBootstrapState::ProviderKeyMismatch, "credential_public_key_differs_from_enrolled_key");

    if (advertised_descriptor.provider_id != kProviderId ||
        ProviderDescriptorDigest(advertised_descriptor).empty())
        return Failure(ProviderBootstrapState::ProviderDescriptorMismatch, "advertised_provider_descriptor_invalid");

    ProviderDescriptor pinned_descriptor;
    std::string pinned_digest;
    if (!trust_store.ResolveDescriptor(std::string(kProviderId), pinned_descriptor, pinned_digest))
        return Failure(ProviderBootstrapState::ProviderDescriptorNotPinned, "owner_pinned_provider_descriptor_missing");
    const auto advertised_digest = ProviderDescriptorDigest(advertised_descriptor);
    if (pinned_digest.empty() || pinned_digest != ProviderDescriptorDigest(pinned_descriptor) ||
        pinned_digest != advertised_digest)
        return Failure(ProviderBootstrapState::ProviderDescriptorMismatch, "advertised_descriptor_differs_from_owner_pin");

    if (backend_config.workspaces.empty())
        return Failure(ProviderBootstrapState::WorkspaceCatalogEmpty, "workspace_backend_catalog_empty");
    for (const auto& [slug, definition] : backend_config.workspaces)
    {
        // VM definitions remain blocked until guest-side process-limit enforcement
        // can be independently attested. process_limit=0 is not evidence of a cap.
        if (definition.vm_base_image.empty())
        {
            if (!ValidContainerDefinition(slug, definition))
                return Failure(ProviderBootstrapState::WorkspaceCatalogInvalid,
                    "container_workspace_definition_invalid:" + slug);
        }
        else
        {
            return Failure(ProviderBootstrapState::WorkspaceCatalogInvalid,
                "guest_process_limit_attestation_missing:" + slug);
        }
    }

    report.state = ProviderBootstrapState::Ready;
    report.key_id = key_material.identity.key_id;
    report.descriptor_digest = advertised_digest;
    report.workspace_count = backend_config.workspaces.size();
    report.detail = "prerequisites_qualified_no_provider_activation_performed";
    return report;
}

} // namespace sovereign::workspace_runtime
