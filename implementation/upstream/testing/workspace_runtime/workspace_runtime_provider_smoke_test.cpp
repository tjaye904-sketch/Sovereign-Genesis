#include "workspace_runtime_provider.hpp"
#include "workspace_runtime_coordinator.hpp"
#include "provider_persistence.hpp"
#include "capability_gate.hpp"
#include "capability_registry.hpp"
#include "governance_service.hpp"
#include "sovereign_host.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <openssl/evp.h>

using namespace sovereign::workspace_runtime;

namespace
{

struct TestKeyPair
{
    std::array<std::uint8_t, 32> private_key{};
    std::array<std::uint8_t, 32> public_key{};
};

bool GenerateKeyPair(TestKeyPair& pair)
{
    EVP_PKEY_CTX* raw_context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    if (raw_context == nullptr)
        return false;
    EVP_PKEY* raw_key = nullptr;
    const bool generated = EVP_PKEY_keygen_init(raw_context) == 1 && EVP_PKEY_keygen(raw_context, &raw_key) == 1;
    EVP_PKEY_CTX_free(raw_context);
    if (!generated || raw_key == nullptr)
        return false;
    std::size_t private_size = pair.private_key.size();
    std::size_t public_size = pair.public_key.size();
    const bool extracted = EVP_PKEY_get_raw_private_key(raw_key, pair.private_key.data(), &private_size) == 1 &&
        EVP_PKEY_get_raw_public_key(raw_key, pair.public_key.data(), &public_size) == 1 &&
        private_size == pair.private_key.size() && public_size == pair.public_key.size();
    EVP_PKEY_free(raw_key);
    return extracted;
}

bool SignReceipt(const TestKeyPair& pair, ProviderReceipt& receipt)
{
    EVP_PKEY* raw_key = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, pair.private_key.data(), pair.private_key.size());
    if (raw_key == nullptr)
        return false;
    EVP_MD_CTX* raw_context = EVP_MD_CTX_new();
    if (raw_context == nullptr)
    {
        EVP_PKEY_free(raw_key);
        return false;
    }
    const auto message = CanonicalReceiptMessage(receipt);
    std::size_t signature_size = receipt.signature.size();
    const bool signed_ok = EVP_DigestSignInit(raw_context, nullptr, nullptr, nullptr, raw_key) == 1 &&
        EVP_DigestSign(raw_context, receipt.signature.data(), &signature_size,
            reinterpret_cast<const unsigned char*>(message.data()), message.size()) == 1 &&
        signature_size == receipt.signature.size();
    EVP_MD_CTX_free(raw_context);
    EVP_PKEY_free(raw_key);
    return signed_ok;
}

bool SignHandshake(const TestKeyPair& pair, ProviderHandshakeResponse& response,
    const ProviderHandshakeChallenge& challenge)
{
    EVP_PKEY* raw_key = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, pair.private_key.data(), pair.private_key.size());
    if (raw_key == nullptr)
        return false;
    EVP_MD_CTX* raw_context = EVP_MD_CTX_new();
    if (raw_context == nullptr)
    {
        EVP_PKEY_free(raw_key);
        return false;
    }
    const auto message = CanonicalProviderHandshakeMessage(challenge, response);
    std::size_t signature_size = response.signature.size();
    const bool signed_ok = !message.empty() &&
        EVP_DigestSignInit(raw_context, nullptr, nullptr, nullptr, raw_key) == 1 &&
        EVP_DigestSign(raw_context, response.signature.data(), &signature_size,
            reinterpret_cast<const unsigned char*>(message.data()), message.size()) == 1 &&
        signature_size == response.signature.size();
    EVP_MD_CTX_free(raw_context);
    EVP_PKEY_free(raw_key);
    return signed_ok;
}

class TestTrustStore final : public ProviderTrustRegistry
{
public:
    void Add(const ProviderPublicKey& key) { keys_[key.provider_id + ":" + key.key_id] = key; }
    bool TrustKey(const ProviderPublicKey& key) override
    {
        if (keys_.contains(key.provider_id + ":" + key.key_id))
            return false;
        Add(key);
        return true;
    }
    bool RotateKey(const std::string& provider_id, const std::string& old_key_id,
        const ProviderPublicKey& replacement, std::uint64_t) override
    {
        const auto old = keys_.find(provider_id + ":" + old_key_id);
        if (old == keys_.end() || replacement.provider_id != provider_id ||
            keys_.contains(provider_id + ":" + replacement.key_id))
            return false;
        keys_.erase(old);
        Add(replacement);
        return true;
    }
    bool RevokeKey(const std::string& provider_id, const std::string& key_id, std::uint64_t) override
    {
        return keys_.erase(provider_id + ":" + key_id) == 1;
    }

    bool PinDescriptor(const ProviderDescriptor& descriptor, std::uint64_t) override
    {
        const auto digest = ProviderDescriptorDigest(descriptor);
        if (digest.empty() || descriptors_.contains(descriptor.provider_id))
            return false;
        descriptors_[descriptor.provider_id] = {descriptor, digest};
        return true;
    }
    bool ReplaceDescriptor(const std::string& provider_id, const std::string& expected_digest,
        const ProviderDescriptor& replacement, std::uint64_t) override
    {
        const auto it = descriptors_.find(provider_id);
        if (it == descriptors_.end() || it->second.second != expected_digest ||
            replacement.provider_id != provider_id)
            return false;
        const auto digest = ProviderDescriptorDigest(replacement);
        if (digest.empty())
            return false;
        it->second = {replacement, digest};
        return true;
    }
    bool RevokeDescriptor(const std::string& provider_id, const std::string& expected_digest,
        std::uint64_t) override
    {
        const auto it = descriptors_.find(provider_id);
        if (it == descriptors_.end() || it->second.second != expected_digest)
            return false;
        descriptors_.erase(it);
        return true;
    }
    bool ResolveDescriptor(const std::string& provider_id, ProviderDescriptor& descriptor,
        std::string& digest) const override
    {
        const auto it = descriptors_.find(provider_id);
        if (it == descriptors_.end())
            return false;
        descriptor = it->second.first;
        digest = it->second.second;
        return true;
    }

    bool RegisterSession(const ProviderSession& session) override
    {
        const auto digest = ProviderSessionNonceDigest(session);
        if (digest.empty() || sessions_.contains(session.session_id))
            return false;
        ProviderSessionRecord record;
        record.provider_id = session.provider_id;
        record.provider_version = session.provider_version;
        record.core_host_id = session.core_host_id;
        record.session_id = session.session_id;
        record.signing_key_id = session.signing_key_id;
        record.session_nonce_digest = digest;
        record.issued_at_unix = session.issued_at_unix;
        record.expires_at_unix = session.expires_at_unix;
        sessions_[session.session_id] = record;
        return true;
    }
    bool ResolveSession(const std::string& session_id, ProviderSessionRecord& record) const override
    {
        const auto it = sessions_.find(session_id);
        if (it == sessions_.end())
            return false;
        record = it->second;
        return true;
    }
    bool RevokeSession(const std::string& provider_id, const std::string& session_id,
        std::uint64_t revoked_at_unix) override
    {
        const auto it = sessions_.find(session_id);
        if (it == sessions_.end() || it->second.provider_id != provider_id ||
            it->second.revoked_at_unix != 0)
            return false;
        it->second.revoked_at_unix = revoked_at_unix;
        return true;
    }

    bool Resolve(const std::string& provider_id, const std::string& key_id, ProviderPublicKey& result) const override
    {
        const auto it = keys_.find(provider_id + ":" + key_id);
        if (it == keys_.end())
            return false;
        result = it->second;
        return true;
    }

    bool Durable() const noexcept override { return false; }

private:
    std::unordered_map<std::string, ProviderPublicKey> keys_;
    std::unordered_map<std::string, std::pair<ProviderDescriptor, std::string>> descriptors_;
    std::unordered_map<std::string, ProviderSessionRecord> sessions_;
};

class TestReplayGuard final : public ProviderReceiptReplayGuard
{
public:
    RuntimeProviderError Accept(const ProviderReceipt& receipt) override
    {
        const auto session_key = receipt.provider_id + ":" + receipt.provider_session_id;
        const auto nonce_key = session_key + ":nonce:" + receipt.core_nonce;
        const auto request_key = session_key + ":request:" + receipt.request_id;
        const auto idempotency_key = session_key + ":idempotency:" + receipt.idempotency_key;
        if (seen_nonces_.contains(nonce_key) || seen_requests_.contains(request_key) ||
            seen_idempotency_.contains(idempotency_key))
            return RuntimeProviderError::ReplayDetected;
        const auto last = last_sequence_[session_key];
        if (receipt.provider_sequence <= last)
            return RuntimeProviderError::SequenceRegression;
        seen_nonces_.insert(nonce_key);
        seen_requests_.insert(request_key);
        seen_idempotency_.insert(idempotency_key);
        last_sequence_[session_key] = receipt.provider_sequence;
        return RuntimeProviderError::Ok;
    }

    bool Durable() const noexcept override { return false; }

private:
    std::unordered_set<std::string> seen_nonces_;
    std::unordered_set<std::string> seen_requests_;
    std::unordered_set<std::string> seen_idempotency_;
    std::unordered_map<std::string, std::uint64_t> last_sequence_;
};

class TestOnlyWorkspaceRuntimeProvider final : public WorkspaceRuntimeProvider
{
public:
    explicit TestOnlyWorkspaceRuntimeProvider(TestKeyPair key_pair, bool stateful = false)
        : key_pair_(std::move(key_pair)), stateful_(stateful)
    {
        descriptor_.provider_id = "test-only.workspace-runtime";
        descriptor_.provider_version = "0.1.0";
        descriptor_.protocol_version = 1;
        descriptor_.supported_substrates = {"container", "microvm"};
        descriptor_.supported_operations = {
            RuntimeOperation::ProbeProvider, RuntimeOperation::Provision, RuntimeOperation::Start,
            RuntimeOperation::Stop, RuntimeOperation::Restart, RuntimeOperation::Suspend,
            RuntimeOperation::InspectInstance, RuntimeOperation::Execute, RuntimeOperation::Snapshot,
            RuntimeOperation::Restore, RuntimeOperation::Destroy};
        descriptor_.test_only = true;
    }

    ProviderDescriptor InspectProvider() const override { return descriptor_; }
    std::string ActivationSigningKeyId() const override { return "test-ed25519-key"; }
    std::string ActivationCatalogDigest() const override
    {
        return "sha256:" + std::string(64, 'c');
    }
    ProviderHandshakeResponse Handshake(const ProviderHandshakeChallenge& challenge) override
    {
        ProviderHandshakeResponse response;
        response.descriptor = descriptor_;
        response.challenge_id = challenge.challenge_id;
        response.session_id = challenge.session_id;
        last_handshake_session_id_ = challenge.session_id;
        response.session_nonce = challenge.session_nonce;
        response.core_host_id = challenge.core_host_id;
        response.signing_key_id = "test-ed25519-key";
        response.responded_at_unix = tamper_expiry_ ?
            challenge.expires_at_unix + 1 : challenge.issued_at_unix;
        if (!SignHandshake(key_pair_, response, challenge))
            return {};
        if (tamper_signature_)
            response.signature[0] ^= 0x80U;
        if (tamper_nonce_)
            response.session_nonce += "-wrong";
        if (tamper_descriptor_)
            response.descriptor.provider_version += "-wrong";
        return response;
    }
    void TamperHandshakeSignature() noexcept { tamper_signature_ = true; }
    void TamperHandshakeNonce() noexcept { tamper_nonce_ = true; }
    void TamperHandshakeDescriptor() noexcept { tamper_descriptor_ = true; }
    void TamperHandshakeExpiry() noexcept { tamper_expiry_ = true; }
    [[nodiscard]] std::uint64_t SubmitCount() const noexcept { return submit_count_; }
    [[nodiscard]] const std::string& LastHandshakeSessionId() const noexcept
    {
        return last_handshake_session_id_;
    }
    [[nodiscard]] const RuntimeAuthorizationEvidence& LastAuthorization() const noexcept
    {
        return last_authorization_;
    }

    ProviderCallResult Submit(const ProviderSession& session, const RuntimeOperationRequest& request) override
    {
        const auto validation = ValidateRuntimeRequest(request);
        if (validation != RuntimeProviderError::Ok)
            return {validation, {}, {}};
        const auto operation = OperationOf(request.payload);
        if (session.provider_id != descriptor_.provider_id || session.provider_version != descriptor_.provider_version ||
            session.signing_key_id != "test-ed25519-key" || !HasOperation(operation))
            return {RuntimeProviderError::UnknownProvider, {}, {}};
        std::unique_lock<std::mutex> state_lock(state_mutex_, std::defer_lock);
        if (stateful_)
            state_lock.lock();
        ++submit_count_;
        last_authorization_ = request.context.authorization;

        ProviderReceipt receipt;
        receipt.provider_id = descriptor_.provider_id;
        receipt.provider_version = descriptor_.provider_version;
        receipt.provider_session_id = session.session_id;
        receipt.provider_session_nonce = session.session_nonce;
        receipt.core_host_id = session.core_host_id;
        receipt.workspace_id_hex = request.context.workspace_id_hex;
        receipt.workspace_slug = request.context.workspace_slug;
        receipt.substrate = request.context.substrate;
        receipt.runtime_instance_id = request.context.runtime_instance_id;
        receipt.instance_generation = request.context.instance_generation;
        receipt.operation = operation;
        receipt.outcome = RuntimeOutcome::Succeeded;
        receipt.request_id = request.context.request_id;
        receipt.idempotency_key = request.context.idempotency_key;
        receipt.core_nonce = request.context.core_nonce;
        receipt.authorization_digest = request.context.authorization.authorization_digest;
        receipt.request_payload_digest = request.context.request_payload_digest;
        receipt.provider_sequence = ++sequence_;
        receipt.observed_at_unix = request.context.issued_at_unix + 1;
        receipt.image_digest = request.context.image_digest;
        receipt.profile_digest = request.context.profile_digest;
        receipt.policy_digest = request.context.policy_digest;
        receipt.observed_resource_policy_digest = request.context.resource_policy_digest;
        receipt.observed_isolation_policy_digest = request.context.isolation_policy_digest;
        receipt.signing_key_id = session.signing_key_id;
        receipt.test_only = true;
        std::string result_output;

        if (stateful_)
        {
            if (operation == RuntimeOperation::ProbeProvider)
            {
                receipt.provider_health = ProviderHealthState::Healthy;
            }
            else if (operation == RuntimeOperation::Provision)
            {
                if (!request.context.runtime_instance_id.empty() ||
                    request.context.instance_generation != 0)
                    return {RuntimeProviderError::InvalidRequest, {}, {}};
                const auto instance_id =
                    "local-workspace-instance-" + std::to_string(++next_instance_);
                InstanceState instance;
                instance.workspace_id_hex = request.context.workspace_id_hex;
                instance.workspace_slug = request.context.workspace_slug;
                instance.generation = 1;
                instance.state = RuntimeInstanceState::Created;
                instances_[instance_id] = instance;
                receipt.runtime_instance_id = instance_id;
                receipt.instance_generation = instance.generation;
                receipt.observed_state = instance.state;
            }
            else
            {
                const auto found = instances_.find(request.context.runtime_instance_id);
                if (found == instances_.end())
                    return {RuntimeProviderError::InvalidRequest, {}, {}};
                auto& instance = found->second;
                if (instance.workspace_id_hex != request.context.workspace_id_hex ||
                    instance.workspace_slug != request.context.workspace_slug)
                    return {RuntimeProviderError::ContextMismatch, {}, {}};
                if (instance.generation != request.context.instance_generation)
                    return {RuntimeProviderError::ContextMismatch, {}, {}};

                switch (operation)
                {
                case RuntimeOperation::Invalid:
                    return {RuntimeProviderError::InvalidRequest, {}, {}};
                case RuntimeOperation::ProbeProvider:
                    break;
                case RuntimeOperation::Provision:
                    return {RuntimeProviderError::InvalidRequest, {}, {}};
                case RuntimeOperation::Start:
                    if (instance.state != RuntimeInstanceState::Created &&
                        instance.state != RuntimeInstanceState::Stopped &&
                        instance.state != RuntimeInstanceState::Suspended)
                        return {RuntimeProviderError::InvalidRequest, {}, {}};
                    instance.state = RuntimeInstanceState::Running;
                    break;
                case RuntimeOperation::Stop:
                    if (instance.state != RuntimeInstanceState::Running &&
                        instance.state != RuntimeInstanceState::Suspended)
                        return {RuntimeProviderError::InvalidRequest, {}, {}};
                    instance.state = RuntimeInstanceState::Stopped;
                    break;
                case RuntimeOperation::Restart:
                    if (instance.state != RuntimeInstanceState::Stopped)
                        return {RuntimeProviderError::InvalidRequest, {}, {}};
                    instance.state = RuntimeInstanceState::Running;
                    break;
                case RuntimeOperation::Suspend:
                    if (instance.state != RuntimeInstanceState::Running)
                        return {RuntimeProviderError::InvalidRequest, {}, {}};
                    instance.state = RuntimeInstanceState::Suspended;
                    break;
                case RuntimeOperation::InspectInstance:
                    if (instance.state == RuntimeInstanceState::Destroyed)
                        return {RuntimeProviderError::InvalidRequest, {}, {}};
                    break;
                case RuntimeOperation::Execute:
                    if (instance.state != RuntimeInstanceState::Running)
                        return {RuntimeProviderError::InvalidRequest, {}, {}};
                    receipt.exit_status = 0;
                    result_output = "deterministic local workspace task output";
                    receipt.result_digest =
                        ComputeRuntimeExecutionResultDigest(*receipt.exit_status, result_output);
                    break;
                case RuntimeOperation::Snapshot:
                {
                    if (instance.state == RuntimeInstanceState::Destroyed)
                        return {RuntimeProviderError::InvalidRequest, {}, {}};
                    const auto& snapshot = std::get<SnapshotRequest>(request.payload);
                    instance.snapshot_id = snapshot.snapshot_id;
                    instance.snapshot_digest =
                        "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
                    receipt.snapshot_manifest_digest = instance.snapshot_digest;
                    break;
                }
                case RuntimeOperation::Restore:
                {
                    const auto& restore = std::get<RestoreRequest>(request.payload);
                    if (instance.state == RuntimeInstanceState::Destroyed ||
                        restore.snapshot_id != instance.snapshot_id ||
                        restore.data_manifest_digest != instance.snapshot_digest ||
                        restore.target_generation != instance.generation + 1)
                        return {RuntimeProviderError::InvalidRequest, {}, {}};
                    instance.generation = restore.target_generation;
                    instance.state = RuntimeInstanceState::Stopped;
                    receipt.snapshot_manifest_digest = instance.snapshot_digest;
                    break;
                }
                case RuntimeOperation::Destroy:
                    if (instance.state != RuntimeInstanceState::Stopped)
                        return {RuntimeProviderError::InvalidRequest, {}, {}};
                    instance.state = RuntimeInstanceState::Destroyed;
                    break;
                }

                receipt.runtime_instance_id = request.context.runtime_instance_id;
                receipt.instance_generation = instance.generation;
                receipt.observed_state = instance.state;
            }
        }
        else
        {
        switch (operation)
        {
            case RuntimeOperation::Invalid:
                return {RuntimeProviderError::InvalidRequest, {}, {}};
            case RuntimeOperation::ProbeProvider:
                receipt.provider_health = ProviderHealthState::Healthy;
                break;
            case RuntimeOperation::Provision:
                receipt.runtime_instance_id = "test-instance-001";
                receipt.instance_generation = 1;
                receipt.observed_state = RuntimeInstanceState::Created;
                break;
            case RuntimeOperation::Start:
            case RuntimeOperation::Restart:
                receipt.observed_state = RuntimeInstanceState::Running;
                break;
            case RuntimeOperation::Stop:
                receipt.observed_state = RuntimeInstanceState::Stopped;
                break;
            case RuntimeOperation::Suspend:
                receipt.observed_state = RuntimeInstanceState::Suspended;
                break;
            case RuntimeOperation::InspectInstance:
                receipt.observed_state = RuntimeInstanceState::Running;
                break;
            case RuntimeOperation::Execute:
                receipt.observed_state = RuntimeInstanceState::Running;
                receipt.exit_status = 0;
                result_output = "approved task output";
                receipt.result_digest = ComputeRuntimeExecutionResultDigest(*receipt.exit_status, result_output);
                break;
            case RuntimeOperation::Snapshot:
                receipt.observed_state = RuntimeInstanceState::Running;
                receipt.snapshot_manifest_digest = "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
                break;
            case RuntimeOperation::Restore:
                receipt.observed_state = RuntimeInstanceState::Stopped;
                receipt.instance_generation = std::get<RestoreRequest>(request.payload).target_generation;
                receipt.snapshot_manifest_digest = std::get<RestoreRequest>(request.payload).data_manifest_digest;
                break;
            case RuntimeOperation::Destroy:
                receipt.observed_state = RuntimeInstanceState::Destroyed;
                break;
        }
        }
        if (!SignReceipt(key_pair_, receipt))
            return {RuntimeProviderError::SignatureInvalid, {}, {}};
        return {RuntimeProviderError::Ok, receipt, result_output};
    }

private:
    bool HasOperation(RuntimeOperation operation) const
    {
        for (const auto supported : descriptor_.supported_operations)
            if (supported == operation)
                return true;
        return false;
    }

    struct InstanceState
    {
        std::string workspace_id_hex;
        std::string workspace_slug;
        std::uint64_t generation{0};
        RuntimeInstanceState state{RuntimeInstanceState::Unknown};
        std::string snapshot_id;
        std::string snapshot_digest;
    };

    TestKeyPair key_pair_;
    ProviderDescriptor descriptor_;
    std::uint64_t sequence_{0};
    std::uint64_t submit_count_{0};
    RuntimeAuthorizationEvidence last_authorization_{};
    bool tamper_signature_{false};
    bool tamper_nonce_{false};
    bool tamper_descriptor_{false};
    bool tamper_expiry_{false};
    bool stateful_{false};
    std::uint64_t next_instance_{0};
    std::mutex state_mutex_;
    std::unordered_map<std::string, InstanceState> instances_;
    std::string last_handshake_session_id_;
};

std::uint64_t NowUnix()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

ProviderRequestContext MakeContext(std::uint64_t now, const std::string& suffix)
{
    ProviderRequestContext context;
    context.request_id = "request-" + suffix;
    context.idempotency_key = "idempotency-" + suffix;
    context.core_nonce = "nonce-" + suffix;
    context.core_host_id = "00112233445566778899aabbccddeeff";
    context.workspace_id_hex = "0123456789abcdef0123456789abcdef";
    context.workspace_slug = "engineering";
    context.substrate = "container";
    context.image_digest = "sha256:1111111111111111111111111111111111111111111111111111111111111111";
    context.profile_digest = "sha256:2222222222222222222222222222222222222222222222222222222222222222";
    context.policy_digest = "sha256:3333333333333333333333333333333333333333333333333333333333333333";
    context.request_payload_digest = "sha256:4444444444444444444444444444444444444444444444444444444444444444";
    context.resource_policy_digest = "sha256:5555555555555555555555555555555555555555555555555555555555555555";
    context.isolation_policy_digest = "sha256:6666666666666666666666666666666666666666666666666666666666666666";
    context.issued_at_unix = now - 1;
    context.expires_at_unix = now + 30;
    context.authorization.owner_decision_id = "owner-decision-" + suffix;
    context.authorization.capability_decision_id = "capability-decision-" + suffix;
    context.authorization.authorization_digest = "sha256:7777777777777777777777777777777777777777777777777777777777777777";
    return context;
}

RuntimeOperationRequest MakeRequest(ProviderRequestContext context, RuntimeRequestPayload payload)
{
    context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(payload);
    return {std::move(context), std::move(payload)};
}

bool Expect(bool condition, const char* message)
{
    if (!condition)
        std::cerr << "FAIL: " << message << '\n';
    return condition;
}

} // namespace

int main()
{
    bool ok = true;
    const auto now = NowUnix();
    TestKeyPair key_pair;
    ok &= Expect(GenerateKeyPair(key_pair), "generate ephemeral Ed25519 keypair");
    if (!ok)
        return 1;

    TestOnlyWorkspaceRuntimeProvider provider(key_pair);
    const auto descriptor = provider.InspectProvider();
    ProviderSession session{
        descriptor.provider_id, descriptor.provider_version, "00112233445566778899aabbccddeeff", "ffeeddccbbaa99887766554433221100",
        std::string(64, 'a'), "test-ed25519-key", now - 10, now + 60};
    ProviderPublicKey public_key{descriptor.provider_id, session.signing_key_id, key_pair.public_key};
    TestTrustStore trust_store;
    trust_store.Add(public_key);
    TestReplayGuard replay_guard;
    Ed25519ProviderReceiptVerifier verifier;
    const ReceiptVerificationPolicy test_policy{true, true, true, 5};
    auto probe = MakeRequest(MakeContext(now, "probe"), ProbeProviderRequest{});
    probe.context.workspace_id_hex.clear();
    probe.context.workspace_slug.clear();
    probe.context.substrate.clear();
    probe.context.image_digest.clear();
    probe.context.profile_digest.clear();
    probe.context.policy_digest.clear();
    probe.context.resource_policy_digest.clear();
    probe.context.isolation_policy_digest.clear();
    probe.context.authorization = {};
    auto probe_result = provider.Submit(session, probe);
    ok &= Expect(probe_result.Ok(), "test provider probe returns signed receipt");
    ok &= Expect(verifier.Verify(descriptor, session, probe, probe_result.receipt, trust_store, replay_guard, now,
        ReceiptVerificationPolicy{true, true, false, 5}) == RuntimeProviderError::ReplayGuardNotDurable,
        "ephemeral replay guard is rejected unless an explicit test policy allows it");
    ok &= Expect(verifier.Verify(descriptor, session, probe, probe_result.receipt, trust_store, replay_guard, now) ==
        RuntimeProviderError::TestProviderNotAllowed, "production default rejects test-only provider");
    ok &= Expect(verifier.Verify(descriptor, session, probe, probe_result.receipt, trust_store, replay_guard, now,
        ReceiptVerificationPolicy{true, false, false, 5}) == RuntimeProviderError::TrustStoreNotDurable,
        "ephemeral trust store is rejected by default even for an explicitly test-enabled provider");
    ok &= Expect(verifier.Verify(descriptor, session, probe, probe_result.receipt, trust_store, replay_guard, now, test_policy) ==
        RuntimeProviderError::Ok, "explicit test policy accepts authenticated probe");

    auto provision = MakeRequest(MakeContext(now, "provision"), ProvisionRequest{"engineering-profile"});
    auto provision_result = provider.Submit(session, provision);
    ok &= Expect(provision_result.Ok(), "provision request returns signed receipt");
    ok &= Expect(provision_result.receipt.runtime_instance_id == "test-instance-001" &&
        provision_result.receipt.instance_generation == 1, "provision receipt binds generated instance identity");
    ok &= Expect(verifier.Verify(descriptor, session, provision, provision_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok,
        "provision receipt verifies with workspace, policy, authorization, and nonce binding");
    ok &= Expect(verifier.Verify(descriptor, session, provision, provision_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::ReplayDetected,
        "replayed receipt nonce/request is rejected");

    auto start_context = MakeContext(now, "start");
    start_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    start_context.instance_generation = provision_result.receipt.instance_generation;
    auto start = MakeRequest(start_context, StartRequest{});
    auto start_result = provider.Submit(session, start);
    ok &= Expect(start_result.Ok(), "start request returns signed receipt");
    ok &= Expect(verifier.Verify(descriptor, session, start, start_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok,
        "start receipt verifies and reports running state");

    auto stop_context = MakeContext(now, "stop");
    stop_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    stop_context.instance_generation = provision_result.receipt.instance_generation;
    auto stop = MakeRequest(stop_context, StopRequest{});
    auto stop_result = provider.Submit(session, stop);
    ok &= Expect(verifier.Verify(descriptor, session, stop, stop_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok &&
        stop_result.receipt.observed_state == RuntimeInstanceState::Stopped,
        "stop operation has a distinct signed stopped-state receipt");

    auto restart_context = MakeContext(now, "restart");
    restart_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    restart_context.instance_generation = provision_result.receipt.instance_generation;
    auto restart = MakeRequest(restart_context, RestartRequest{});
    auto restart_result = provider.Submit(session, restart);
    ok &= Expect(verifier.Verify(descriptor, session, restart, restart_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok &&
        restart_result.receipt.observed_state == RuntimeInstanceState::Running,
        "restart operation has a distinct signed running-state receipt");

    auto suspend_context = MakeContext(now, "suspend");
    suspend_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    suspend_context.instance_generation = provision_result.receipt.instance_generation;
    auto suspend = MakeRequest(suspend_context, SuspendRequest{});
    auto suspend_result = provider.Submit(session, suspend);
    ok &= Expect(verifier.Verify(descriptor, session, suspend, suspend_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok &&
        suspend_result.receipt.observed_state == RuntimeInstanceState::Suspended,
        "suspend operation has a distinct signed suspended-state receipt");

    auto duplicate_idempotency_context = MakeContext(now, "duplicate-idempotency");
    duplicate_idempotency_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    duplicate_idempotency_context.instance_generation = provision_result.receipt.instance_generation;
    duplicate_idempotency_context.idempotency_key = start_context.idempotency_key;
    auto duplicate_idempotency = MakeRequest(duplicate_idempotency_context, StopRequest{});
    auto duplicate_idempotency_result = provider.Submit(session, duplicate_idempotency);
    ok &= Expect(verifier.Verify(descriptor, session, duplicate_idempotency, duplicate_idempotency_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::ReplayDetected,
        "reused idempotency key is rejected even with a fresh request nonce");

    auto unsupported_substrate_context = MakeContext(now, "unsupported-substrate");
    unsupported_substrate_context.substrate = "vmware";
    auto unsupported_substrate = MakeRequest(unsupported_substrate_context, ProvisionRequest{"engineering-profile"});
    auto unsupported_substrate_result = provider.Submit(session, unsupported_substrate);
    ok &= Expect(verifier.Verify(descriptor, session, unsupported_substrate, unsupported_substrate_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::UnsupportedOperation,
        "provider cannot satisfy an unadvertised workspace substrate");

    auto read_only_context = MakeContext(now, "read-only-inspect");
    read_only_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    read_only_context.instance_generation = provision_result.receipt.instance_generation;
    read_only_context.authorization = {};
    auto read_only_inspect = MakeRequest(read_only_context, InspectInstanceRequest{});
    auto read_only_result = provider.Submit(session, read_only_inspect);
    ok &= Expect(read_only_result.Ok() && verifier.Verify(descriptor, session, read_only_inspect,
        read_only_result.receipt, trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok,
        "read-only instance inspection does not manufacture an owner approval requirement");

    auto execute_context = MakeContext(now, "execute");
    execute_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    execute_context.instance_generation = provision_result.receipt.instance_generation;
    auto execute = MakeRequest(execute_context, ExecuteRequest{
        "build-task", ComputeRuntimeExecutionTaskDigest(
            "build-task", "workspace.runtime.execute", "workspace/build", {"--version"}, 5000),
        "workspace.runtime.execute", "workspace/build", {"--version"}, 5000});
    auto execute_result = provider.Submit(session, execute);
    ok &= Expect(verifier.Verify(descriptor, session, execute, execute_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok,
        "approved task envelope produces a signed result receipt without shell-string execution");

    auto snapshot_context = MakeContext(now, "snapshot");
    snapshot_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    snapshot_context.instance_generation = provision_result.receipt.instance_generation;
    auto snapshot = MakeRequest(snapshot_context, SnapshotRequest{"snapshot-001",
        "sha256:9999999999999999999999999999999999999999999999999999999999999999"});
    auto snapshot_result = provider.Submit(session, snapshot);
    ok &= Expect(verifier.Verify(descriptor, session, snapshot, snapshot_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok,
        "snapshot receipt binds the workspace and returns a manifest digest");

    auto restore_context = MakeContext(now, "restore");
    restore_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    restore_context.instance_generation = provision_result.receipt.instance_generation;
    auto restore = MakeRequest(restore_context, RestoreRequest{"snapshot-001",
        "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", 2});
    auto restore_result = provider.Submit(session, restore);
    ok &= Expect(verifier.Verify(descriptor, session, restore, restore_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok &&
        restore_result.receipt.instance_generation == 2,
        "restore receipt advances generation only to the authorized target generation");

    auto destroy_context = MakeContext(now, "destroy");
    destroy_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    destroy_context.instance_generation = 2;
    auto destroy = MakeRequest(destroy_context, DestroyRequest{"retention-decision-01",
        "sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"});
    auto destroy_result = provider.Submit(session, destroy);
    ok &= Expect(verifier.Verify(descriptor, session, destroy, destroy_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::Ok,
        "destroy requires and preserves retention and recovery decision evidence");
    auto restricted_descriptor = descriptor;
    restricted_descriptor.supported_operations.erase(
        std::remove(restricted_descriptor.supported_operations.begin(), restricted_descriptor.supported_operations.end(),
            RuntimeOperation::Destroy), restricted_descriptor.supported_operations.end());
    ok &= Expect(verifier.Verify(restricted_descriptor, session, destroy, destroy_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::UnsupportedOperation,
        "provider operation absent from its trusted descriptor is rejected");

    auto tampered = start_result.receipt;
    tampered.signature[0] ^= 0x01U;
    ok &= Expect(verifier.Verify(descriptor, session, start, tampered,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::SignatureInvalid,
        "tampered Ed25519 receipt is rejected before replay-ledger mutation");

    auto wrong_scope = start_result.receipt;
    wrong_scope.workspace_slug = "personal";
    ok &= Expect(SignReceipt(key_pair, wrong_scope), "resign wrong-scope test receipt");
    ok &= Expect(verifier.Verify(descriptor, session, start, wrong_scope,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::ContextMismatch,
        "signed receipt for another workspace is rejected");

    auto regression_context = MakeContext(now, "sequence-regression");
    regression_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    regression_context.instance_generation = provision_result.receipt.instance_generation;
    auto inspect = MakeRequest(regression_context, InspectInstanceRequest{});
    auto regression_result = provider.Submit(session, inspect);
    regression_result.receipt.provider_sequence = 1;
    ok &= Expect(SignReceipt(key_pair, regression_result.receipt), "resign sequence-regression receipt");
    ok &= Expect(verifier.Verify(descriptor, session, inspect, regression_result.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::SequenceRegression,
        "provider sequence regression is rejected");

    auto payload_tamper = MakeRequest(MakeContext(now, "payload-tamper"), ExecuteRequest{
        "build-task", ComputeRuntimeExecutionTaskDigest(
            "build-task", "workspace.runtime.execute", "workspace/build", {"--version"}, 5000),
        "workspace.runtime.execute", "workspace/build", {"--version"}, 5000});
    std::get<ExecuteRequest>(payload_tamper.payload).arguments[0] = "--delete-all";
    ok &= Expect(ValidateRuntimeRequest(payload_tamper) == RuntimeProviderError::InvalidRequest,
        "typed request payload cannot be changed without invalidating its canonical digest");

    auto missing_auth = MakeRequest(MakeContext(now, "missing-auth"), ProvisionRequest{"engineering-profile"});
    missing_auth.context.authorization = {};
    ok &= Expect(ValidateRuntimeRequest(missing_auth) == RuntimeProviderError::MissingAuthorization,
        "mutating request without Core approval evidence fails closed");

    auto unsafe_execute_context = MakeContext(now, "unsafe-execute");
    unsafe_execute_context.runtime_instance_id = provision_result.receipt.runtime_instance_id;
    unsafe_execute_context.instance_generation = provision_result.receipt.instance_generation;
    auto unsafe_execute = MakeRequest(unsafe_execute_context, ExecuteRequest{
        "build-task", ComputeRuntimeExecutionTaskDigest(
            "build-task", "workspace.runtime.execute", "../host", {"--version"}, 5000),
        "workspace.runtime.execute", "../host", {"--version"}, 5000});
    ok &= Expect(ValidateRuntimeRequest(unsafe_execute) == RuntimeProviderError::InvalidRequest,
        "path traversal in task working directory is rejected");

    auto expired_session = session;
    expired_session.issued_at_unix = now - 30;
    expired_session.expires_at_unix = now - 20;
    auto expired_probe_context = MakeContext(now - 25, "expired-probe");
    expired_probe_context.expires_at_unix = now - 21;
    expired_probe_context.workspace_id_hex.clear();
    expired_probe_context.workspace_slug.clear();
    expired_probe_context.substrate.clear();
    expired_probe_context.image_digest.clear();
    expired_probe_context.profile_digest.clear();
    expired_probe_context.policy_digest.clear();
    expired_probe_context.resource_policy_digest.clear();
    expired_probe_context.isolation_policy_digest.clear();
    expired_probe_context.authorization = {};
    auto expired_probe = MakeRequest(expired_probe_context, ProbeProviderRequest{});
    auto expired_receipt = provider.Submit(session, expired_probe);
    ok &= Expect(expired_receipt.Ok(), "test provider creates expired-session receipt fixture");
    ok &= Expect(verifier.Verify(descriptor, expired_session, expired_probe, expired_receipt.receipt,
        trust_store, replay_guard, now, test_policy) == RuntimeProviderError::SessionExpired,
        "expired provider session is rejected");

    // Core-owned coordinator: owner approval and capability state are re-read
    // from Core services; caller-supplied authorization fields are overwritten.
    const auto coordinator_root = std::filesystem::temp_directory_path() / "sovereign-runtime-coordinator-test";
    std::error_code coordinator_fs_error;
    std::filesystem::remove_all(coordinator_root, coordinator_fs_error);
    sovereign::governance::GovernanceService governance_service;
    ok &= Expect(governance_service.Open(coordinator_root / "governance") == sovereign::governance::GovernanceError::Ok,
        "open durable Governance service for coordinator");
    sovereign::capability::CapabilityRegistry capability_registry;
    ok &= Expect(capability_registry.Open(coordinator_root / "capabilities") ==
        sovereign::capability::CapabilityError::Ok, "open capability registry for coordinator");
    ok &= Expect(capability_registry.SeedDefaults().Ok(), "seed runtime capability defaults");
    sovereign::capability::CapabilityGate capability_gate(capability_registry);

    sovereign::PrincipalId requester{};
    requester.bytes[0] = 0x31;
    sovereign::PrincipalId owner{};
    owner.bytes[0] = 0x42;

    TestOnlyWorkspaceRuntimeProvider coordinator_provider(key_pair);
    const auto coordinator_descriptor = coordinator_provider.InspectProvider();
    TestTrustStore coordinator_trust_store;
    coordinator_trust_store.Add(public_key);
    ok &= Expect(coordinator_trust_store.PinDescriptor(coordinator_descriptor, NowUnix()) &&
        coordinator_trust_store.RegisterSession(session),
        "owner-pinned provider descriptor and active session fixture are present in Core trust registry");
    TestReplayGuard coordinator_replay_guard;
    sovereign::audit::AuditLog coordinator_audit;
    ok &= Expect(coordinator_audit.Open(coordinator_root / "audit") == sovereign::audit::AuditError::Ok,
        "open Core audit log for runtime coordinator");
    const ReceiptVerificationPolicy coordinator_test_policy{true, true, true, 5};
    WorkspaceRuntimeCoordinator coordinator(
        governance_service, capability_gate, coordinator_provider, coordinator_descriptor, session,
        coordinator_trust_store, coordinator_replay_guard, coordinator_audit, coordinator_test_policy);

    const auto coordinator_now = NowUnix() + 5;
    auto coordinator_context = MakeContext(coordinator_now, "coordinator-provision");
    RuntimeRequestPayload coordinator_payload = ProvisionRequest{"engineering-profile"};
    const auto coordinator_evidence =
        RuntimeAuthorizationEvidenceRef(coordinator_context, coordinator_payload);
    ok &= Expect(!coordinator_evidence.empty(), "produce request-bound Governance evidence reference");

    auto pending_decision = governance_service.RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator, "workspace.runtime.provision",
        "Provision the engineering workspace runtime", coordinator_evidence);
    ok &= Expect(pending_decision.Ok(), "create pending owner decision for exact runtime request");
    auto wrong_action_decision = governance_service.RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator, "workspace.runtime.destroy",
        "Destroy the engineering workspace runtime", coordinator_evidence);
    ok &= Expect(wrong_action_decision.Ok(), "create a different-action decision fixture");
    if (wrong_action_decision.Ok())
        ok &= Expect(governance_service.Approve(owner, sovereign::governance::GovernanceRole::Owner,
            wrong_action_decision.value, "approved wrong action").Ok(),
            "approve wrong-action fixture as owner");

    auto approved_decision = governance_service.RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator, "workspace.runtime.provision",
        "Provision the engineering workspace runtime", coordinator_evidence);
    ok &= Expect(approved_decision.Ok(), "create owner decision for runtime provisioning");
    if (approved_decision.Ok())
        ok &= Expect(governance_service.Approve(owner, sovereign::governance::GovernanceRole::Owner,
            approved_decision.value, "owner approved exact request").Ok(),
            "owner approves exact runtime request");

    const ReceiptVerificationPolicy production_store_policy{true, false, false, 5};
    WorkspaceRuntimeCoordinator ephemeral_store_coordinator(
        governance_service, capability_gate, coordinator_provider, coordinator_descriptor, session,
        coordinator_trust_store, coordinator_replay_guard, coordinator_audit, production_store_policy);
    auto ephemeral_trust_result = ephemeral_store_coordinator.Dispatch(
        requester, std::nullopt, coordinator_context, coordinator_payload, coordinator_now);
    ok &= Expect(ephemeral_trust_result.error == RuntimeProviderError::TrustStoreNotDurable &&
        coordinator_provider.SubmitCount() == 0,
        "production coordinator refuses an ephemeral trust store before provider submission");

    SqliteProviderTrustStore durable_trust_store((coordinator_root / "provider-trust.sqlite").string());
    ok &= Expect(durable_trust_store.Ready() && durable_trust_store.Durable(),
        "open durable provider trust store for coordinator fail-closed test");
    ok &= Expect(durable_trust_store.TrustKey(public_key) &&
        durable_trust_store.PinDescriptor(coordinator_descriptor, NowUnix()) &&
        durable_trust_store.RegisterSession(session),
        "persist provider key, descriptor, and session for replay-guard fail-closed test");
    WorkspaceRuntimeCoordinator ephemeral_replay_coordinator(
        governance_service, capability_gate, coordinator_provider, coordinator_descriptor, session,
        durable_trust_store, coordinator_replay_guard, coordinator_audit, production_store_policy);
    auto ephemeral_replay_result = ephemeral_replay_coordinator.Dispatch(
        requester, std::nullopt, coordinator_context, coordinator_payload, coordinator_now);
    ok &= Expect(ephemeral_replay_result.error == RuntimeProviderError::ReplayGuardNotDurable &&
        coordinator_provider.SubmitCount() == 0,
        "production coordinator refuses an ephemeral replay guard before provider submission");

    auto no_decision = coordinator.Dispatch(requester, std::nullopt, coordinator_context, coordinator_payload, coordinator_now);
    ok &= Expect(no_decision.error == RuntimeProviderError::GovernanceDenied &&
        coordinator_provider.SubmitCount() == 0,
        "mutating dispatch without owner decision is denied before provider submission");
    if (pending_decision.Ok())
    {
        auto pending_result = coordinator.Dispatch(requester, pending_decision.value, coordinator_context,
            coordinator_payload, coordinator_now);
        ok &= Expect(pending_result.error == RuntimeProviderError::GovernanceDenied,
            "pending Governance decision cannot authorize dispatch");
    }
    if (wrong_action_decision.Ok())
    {
        auto wrong_action_result = coordinator.Dispatch(requester, wrong_action_decision.value, coordinator_context,
            coordinator_payload, coordinator_now);
        ok &= Expect(wrong_action_result.error == RuntimeProviderError::GovernanceDenied,
            "decision for another operation cannot authorize dispatch");
    }
    if (approved_decision.Ok())
    {
        auto capability_locked = coordinator.Dispatch(requester, approved_decision.value, coordinator_context,
            coordinator_payload, coordinator_now);
        ok &= Expect(capability_locked.error == RuntimeProviderError::CapabilityDenied &&
            coordinator_provider.SubmitCount() == 0,
            "approved Governance decision cannot bypass a locked runtime capability");
    }

    ok &= Expect(capability_registry.SetLockState("workspace.runtime.manage",
        sovereign::capability::CapabilityLockState::Unlocked).Ok(),
        "owner unlocks runtime management capability");
    ok &= Expect(capability_registry.SetEnabled("workspace.runtime.manage", true).Ok(),
        "owner enables runtime management capability");
    RuntimeDispatchResult provision_dispatch;
    if (approved_decision.Ok())
        provision_dispatch = coordinator.Dispatch(requester, approved_decision.value, coordinator_context,
            coordinator_payload, coordinator_now);
    ok &= Expect(provision_dispatch.Ok() && provision_dispatch.receipt.runtime_instance_id == "test-instance-001",
        "Core coordinator dispatches only after owner and capability gates, then verifies signed receipt");
    if (approved_decision.Ok())
    {
        const auto& authorization = coordinator_provider.LastAuthorization();
        ok &= Expect(authorization.owner_decision_id == ::sovereign::ToHex(approved_decision.value.bytes) &&
            authorization.capability_decision_id.find("capability-gate:workspace.runtime.manage:") == 0 &&
            authorization.authorization_digest.rfind("sha256:", 0) == 0,
            "coordinator replaces caller evidence with Core-derived owner, capability, and digest evidence");
        auto replayed_dispatch = coordinator.Dispatch(requester, approved_decision.value, coordinator_context,
            coordinator_payload, coordinator_now);
        ok &= Expect(replayed_dispatch.error == RuntimeProviderError::ReplayDetected,
            "coordinator cannot replay an already-accepted request");
        auto changed_context = coordinator_context;
        changed_context.request_id = "request-coordinator-changed";
        auto reused_approval = coordinator.Dispatch(requester, approved_decision.value, changed_context,
            coordinator_payload, coordinator_now);
        ok &= Expect(reused_approval.error == RuntimeProviderError::GovernanceDenied,
            "owner approval cannot be reused for a different request ID");
    }

    // Exercise every mutating lifecycle operation through the Core coordinator.
    // Each request receives its own exact evidence reference and separate Owner approval.
    const auto dispatch_approved_lifecycle = [&](const std::string& suffix,
        const std::string& action, RuntimeRequestPayload payload,
        RuntimeInstanceState expected_state, std::uint64_t context_generation,
        std::uint64_t expected_generation) {
        auto context = MakeContext(coordinator_now, suffix);
        context.runtime_instance_id = provision_dispatch.receipt.runtime_instance_id;
        context.instance_generation = context_generation;
        const auto evidence = RuntimeAuthorizationEvidenceRef(context, payload);
        auto decision = governance_service.RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            action, "Owner approval for " + suffix, evidence);
        if (!decision.Ok())
            return false;
        if (!governance_service.Approve(owner, sovereign::governance::GovernanceRole::Owner,
                decision.value, "Owner approved exact " + suffix).Ok())
            return false;
        const auto operation = OperationOf(payload);
        const auto dispatched = coordinator.Dispatch(
            requester, decision.value, context, std::move(payload), coordinator_now);
        return dispatched.Ok() && dispatched.receipt.operation == operation &&
            dispatched.receipt.observed_state == expected_state &&
            dispatched.receipt.instance_generation == expected_generation;
    };
    if (provision_dispatch.Ok())
    {
        ok &= Expect(dispatch_approved_lifecycle("coordinator-start", "workspace.runtime.start",
            StartRequest{}, RuntimeInstanceState::Running, 1, 1),
            "Core lifecycle dispatch requires exact Owner approval for start");
        ok &= Expect(dispatch_approved_lifecycle("coordinator-stop", "workspace.runtime.stop",
            StopRequest{}, RuntimeInstanceState::Stopped, 1, 1),
            "Core lifecycle dispatch requires exact Owner approval for stop");
        ok &= Expect(dispatch_approved_lifecycle("coordinator-restart", "workspace.runtime.restart",
            RestartRequest{}, RuntimeInstanceState::Running, 1, 1),
            "Core lifecycle dispatch requires exact Owner approval for restart");
        ok &= Expect(dispatch_approved_lifecycle("coordinator-suspend", "workspace.runtime.suspend",
            SuspendRequest{}, RuntimeInstanceState::Suspended, 1, 1),
            "Core lifecycle dispatch requires exact Owner approval for suspend");
        ok &= Expect(dispatch_approved_lifecycle("coordinator-snapshot", "workspace.runtime.snapshot",
            SnapshotRequest{"coordinator-snapshot",
                "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"},
            RuntimeInstanceState::Running, 1, 1),
            "Core lifecycle dispatch requires exact Owner approval for snapshot");
        ok &= Expect(dispatch_approved_lifecycle("coordinator-restore", "workspace.runtime.restore",
            RestoreRequest{"coordinator-snapshot",
                "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", 2},
            RuntimeInstanceState::Stopped, 1, 2),
            "Core lifecycle dispatch binds restore approval to the snapshot and next generation");
        ok &= Expect(dispatch_approved_lifecycle("coordinator-destroy", "workspace.runtime.destroy",
            DestroyRequest{"retention-decision-02",
                "sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"},
            RuntimeInstanceState::Destroyed, 2, 2),
            "Core lifecycle dispatch requires exact Owner approval and recovery evidence for destroy");
    }

    auto inspect_context = MakeContext(coordinator_now, "coordinator-inspect");
    inspect_context.runtime_instance_id = provision_dispatch.receipt.runtime_instance_id;
    inspect_context.instance_generation = provision_dispatch.receipt.instance_generation;
    inspect_context.authorization = {};
    auto inspect_dispatch = coordinator.Dispatch(requester, std::nullopt, inspect_context,
        InspectInstanceRequest{}, coordinator_now);
    ok &= Expect(inspect_dispatch.Ok() && inspect_dispatch.receipt.observed_state == RuntimeInstanceState::Running,
        "read-only inspection uses the dedicated inspect capability without manufacturing owner approval");

    auto mismatched_descriptor = coordinator_descriptor;
    mismatched_descriptor.provider_version = "9.9.9";
    WorkspaceRuntimeCoordinator mismatched_coordinator(
        governance_service, capability_gate, coordinator_provider, mismatched_descriptor, session,
        coordinator_trust_store, coordinator_replay_guard, coordinator_audit, coordinator_test_policy);
    auto mismatch_result = mismatched_coordinator.Dispatch(requester, std::nullopt, inspect_context,
        InspectInstanceRequest{}, coordinator_now);
    ok &= Expect(mismatch_result.error == RuntimeProviderError::ProviderDescriptorMismatch,
        "live provider descriptor must exactly match the owner-pinned descriptor");

    auto coordinator_execute_context = MakeContext(coordinator_now, "coordinator-execute");
    coordinator_execute_context.runtime_instance_id = provision_dispatch.receipt.runtime_instance_id;
    coordinator_execute_context.instance_generation = provision_dispatch.receipt.instance_generation;
    RuntimeRequestPayload execute_payload = ExecuteRequest{
        "coordinator-task", ComputeRuntimeExecutionTaskDigest(
            "coordinator-task", "workspace.runtime.execute", "workspace/build", {"--version"}, 5000),
        "workspace.runtime.execute", "workspace/build", {"--version"}, 5000};
    const auto execute_evidence = RuntimeAuthorizationEvidenceRef(coordinator_execute_context, execute_payload);
    auto execute_decision = governance_service.RequestDecision(
        requester, sovereign::governance::GovernanceRole::Operator, "workspace.runtime.execute",
        "Execute the approved engineering task", execute_evidence);
    ok &= Expect(execute_decision.Ok(), "create owner decision for exact execution request");
    if (execute_decision.Ok())
        ok &= Expect(governance_service.Approve(owner, sovereign::governance::GovernanceRole::Owner,
            execute_decision.value, "owner approved exact execution request").Ok(),
            "owner approves execution request");
    if (execute_decision.Ok())
    {
        auto execute_locked = coordinator.Dispatch(requester, execute_decision.value, coordinator_execute_context,
            execute_payload, coordinator_now);
        ok &= Expect(execute_locked.error == RuntimeProviderError::CapabilityDenied,
            "execution requires its separate owner-unlocked capability");
    }
    ok &= Expect(capability_registry.SetLockState("workspace.runtime.execute",
        sovereign::capability::CapabilityLockState::Unlocked).Ok(),
        "owner unlocks runtime execution capability");
    ok &= Expect(capability_registry.SetEnabled("workspace.runtime.execute", true).Ok(),
        "owner enables runtime execution capability");
    if (execute_decision.Ok())
    {
        auto execute_dispatch = coordinator.Dispatch(requester, execute_decision.value, coordinator_execute_context,
            execute_payload, coordinator_now);
        ok &= Expect(execute_dispatch.Ok() && execute_dispatch.receipt.exit_status == 0 &&
            execute_dispatch.result_output == "approved task output",
            "Core coordinator verifies the signed execution-result digest before returning output after separate Governance and CapabilityGate approvals");
    }

    if (approved_decision.Ok())
    {
        auto wrong_actor = coordinator.Dispatch(owner, approved_decision.value, coordinator_context,
            coordinator_payload, coordinator_now);
        ok &= Expect(wrong_actor.error == RuntimeProviderError::GovernanceDenied,
            "approved request cannot be dispatched by a different authenticated principal");
    }
    const auto audit_chain_before_tamper = coordinator_audit.VerifyChain();
    ok &= Expect(audit_chain_before_tamper.Ok() && audit_chain_before_tamper.value,
        "all coordinator attempts are recorded in a valid append-only audit chain");

    auto auto_rule = sovereign::governance::DefaultGovernanceRule("workspace.runtime.provision");
    auto_rule.allow_auto_approval = true;
    governance_service.SetRule(auto_rule);
    auto auto_context = MakeContext(coordinator_now, "coordinator-auto-approved");
    RuntimeRequestPayload auto_payload = ProvisionRequest{"engineering-profile"};
    const auto auto_evidence = RuntimeAuthorizationEvidenceRef(auto_context, auto_payload);
    auto auto_decision = governance_service.RequestDecision(
        owner, sovereign::governance::GovernanceRole::Owner, "workspace.runtime.provision",
        "Automatically approved fixture that must not dispatch", auto_evidence);
    ok &= Expect(auto_decision.Ok(), "create auto-approved owner-role decision fixture");
    if (auto_decision.Ok())
    {
        auto auto_record = governance_service.Get(auto_decision.value);
        ok &= Expect(auto_record.Ok() && auto_record.value.is_auto_approved &&
            auto_record.value.resolved_by_role == sovereign::governance::GovernanceRole::Owner,
            "Governance records auto-approval provenance and resolver role");
        governance_service.SetRule(sovereign::governance::DefaultGovernanceRule("workspace.runtime.provision"));
        auto auto_approval_attempt = coordinator.Dispatch(owner, auto_decision.value, auto_context,
            auto_payload, coordinator_now);
        ok &= Expect(auto_approval_attempt.error == RuntimeProviderError::GovernanceDenied,
            "runtime coordinator rejects previously auto-approved decisions even after rule changes");
    }
        // Deterministic local workspace provider: exercise a real stateful lifecycle
    // through the existing Core coordinator, with no host or external side effects.
    TestOnlyWorkspaceRuntimeProvider local_workspace_provider(key_pair, true);
    const auto local_descriptor = local_workspace_provider.InspectProvider();
    auto local_session = session;
    local_session.session_id = std::string(32, 'd');
    local_session.session_nonce = std::string(64, 'e');
    TestTrustStore local_trust_store;
    local_trust_store.Add(public_key);
    ok &= Expect(local_trust_store.PinDescriptor(local_descriptor, coordinator_now) &&
        local_trust_store.RegisterSession(local_session),
        "pin deterministic local provider descriptor and session");
    TestReplayGuard local_replay_guard;
    WorkspaceRuntimeCoordinator local_workspace_coordinator(
        governance_service, capability_gate, local_workspace_provider, local_descriptor,
        local_session, local_trust_store, local_replay_guard, coordinator_audit,
        coordinator_test_policy);

    ok &= Expect(capability_registry.SetLockState("workspace.runtime.inspect",
        sovereign::capability::CapabilityLockState::Unlocked).Ok() &&
        capability_registry.SetEnabled("workspace.runtime.inspect", true).Ok(),
        "enable scoped workspace inspection for deterministic local lifecycle");
    ok &= Expect(capability_registry.SetLockState("workspace.runtime.execute",
        sovereign::capability::CapabilityLockState::Unlocked).Ok() &&
        capability_registry.SetEnabled("workspace.runtime.execute", true).Ok(),
        "enable scoped workspace execution for deterministic local lifecycle");

    const auto dispatch_local_mutation = [&](const std::string& suffix,
        const std::string& action, RuntimeRequestPayload payload,
        const std::string& instance_id, std::uint64_t generation)
        -> std::optional<RuntimeDispatchResult> {
        auto context = MakeContext(coordinator_now, suffix);
        context.runtime_instance_id = instance_id;
        context.instance_generation = generation;
        const auto evidence = RuntimeAuthorizationEvidenceRef(context, payload);
        auto decision = governance_service.RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            action, "Owner approval for deterministic local workspace " + suffix, evidence);
        if (!decision.Ok() ||
            !governance_service.Approve(owner, sovereign::governance::GovernanceRole::Owner,
                decision.value, "Owner approved deterministic local workspace " + suffix).Ok())
            return std::nullopt;
        return local_workspace_coordinator.Dispatch(
            requester, decision.value, context, std::move(payload), coordinator_now);
    };

    auto local_provision = dispatch_local_mutation(
        "local-workspace-provision", "workspace.runtime.provision",
        ProvisionRequest{"engineering-profile"}, "", 0);
    ok &= Expect(local_provision.has_value() && local_provision->Ok() &&
        local_provision->receipt.observed_state == RuntimeInstanceState::Created &&
        !local_provision->receipt.runtime_instance_id.empty(),
        "provision a deterministic isolated local workspace");
    const auto local_instance_id = local_provision
        ? local_provision->receipt.runtime_instance_id : std::string{};
    const auto local_generation = local_provision
        ? local_provision->receipt.instance_generation : 0;

    auto local_start = dispatch_local_mutation(
        "local-workspace-start", "workspace.runtime.start",
        StartRequest{}, local_instance_id, local_generation);
    ok &= Expect(local_start.has_value() && local_start->Ok() &&
        local_start->receipt.observed_state == RuntimeInstanceState::Running,
        "start the provisioned local workspace");

    auto local_inspect_context = MakeContext(coordinator_now, "local-workspace-inspect");
    local_inspect_context.runtime_instance_id = local_instance_id;
    local_inspect_context.instance_generation = local_generation;
    auto local_inspect = local_workspace_coordinator.Dispatch(
        requester, std::nullopt, local_inspect_context, InspectInstanceRequest{}, coordinator_now);
    ok &= Expect(local_inspect.Ok() &&
        local_inspect.receipt.observed_state == RuntimeInstanceState::Running,
        "independently inspect the running local workspace without mutating it");

    const auto local_task_digest = ComputeRuntimeExecutionTaskDigest(
        "local-health-check", "workspace.runtime.execute",
        "workspace", {"--self-test"}, 5000);
    auto local_execute = dispatch_local_mutation(
        "local-workspace-execute", "workspace.runtime.execute",
        ExecuteRequest{"local-health-check", local_task_digest,
            "workspace.runtime.execute", "workspace", {"--self-test"}, 5000},
        local_instance_id, local_generation);
    ok &= Expect(local_execute.has_value() && local_execute->Ok() &&
        local_execute->receipt.exit_status == std::optional<int>(0) &&
        !local_execute->result_output.empty(),
        "execute a bounded typed task inside the isolated local workspace");

    auto local_stop = dispatch_local_mutation(
        "local-workspace-stop", "workspace.runtime.stop",
        StopRequest{}, local_instance_id, local_generation);
    ok &= Expect(local_stop.has_value() && local_stop->Ok() &&
        local_stop->receipt.observed_state == RuntimeInstanceState::Stopped,
        "stop the local workspace");

    auto local_restart = dispatch_local_mutation(
        "local-workspace-restart", "workspace.runtime.restart",
        RestartRequest{}, local_instance_id, local_generation);
    ok &= Expect(local_restart.has_value() && local_restart->Ok() &&
        local_restart->receipt.observed_state == RuntimeInstanceState::Running,
        "restart the local workspace");

    auto local_suspend = dispatch_local_mutation(
        "local-workspace-suspend", "workspace.runtime.suspend",
        SuspendRequest{}, local_instance_id, local_generation);
    ok &= Expect(local_suspend.has_value() && local_suspend->Ok() &&
        local_suspend->receipt.observed_state == RuntimeInstanceState::Suspended,
        "suspend the local workspace");

    auto local_snapshot = dispatch_local_mutation(
        "local-workspace-snapshot", "workspace.runtime.snapshot",
        SnapshotRequest{"local-snapshot-001",
            "sha256:9999999999999999999999999999999999999999999999999999999999999999"},
        local_instance_id, local_generation);
    ok &= Expect(local_snapshot.has_value() && local_snapshot->Ok() &&
        local_snapshot->receipt.observed_state == RuntimeInstanceState::Suspended &&
        !local_snapshot->receipt.snapshot_manifest_digest.empty(),
        "snapshot the suspended local workspace with a signed manifest receipt");

    auto local_restore = dispatch_local_mutation(
        "local-workspace-restore", "workspace.runtime.restore",
        RestoreRequest{"local-snapshot-001",
            "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", 2},
        local_instance_id, local_generation);
    ok &= Expect(local_restore.has_value() && local_restore->Ok() &&
        local_restore->receipt.instance_generation == 2 &&
        local_restore->receipt.observed_state == RuntimeInstanceState::Stopped,
        "restore the local workspace into a new stopped generation");

    auto local_destroy = dispatch_local_mutation(
        "local-workspace-destroy", "workspace.runtime.destroy",
        DestroyRequest{"local-retention-decision",
            "sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"},
        local_instance_id, 2);
    ok &= Expect(local_destroy.has_value() && local_destroy->Ok() &&
        local_destroy->receipt.observed_state == RuntimeInstanceState::Destroyed,
        "destroy the stopped local workspace with explicit retention evidence");

    auto cross_workspace_context = MakeContext(coordinator_now, "local-cross-workspace-inspect");
    cross_workspace_context.workspace_id_hex = "fedcba9876543210fedcba9876543210";
    cross_workspace_context.workspace_slug = "personal";
    cross_workspace_context.runtime_instance_id = local_instance_id;
    cross_workspace_context.instance_generation = 2;
    auto cross_workspace_inspect = local_workspace_coordinator.Dispatch(
        requester, std::nullopt, cross_workspace_context, InspectInstanceRequest{}, coordinator_now);
    ok &= Expect(cross_workspace_inspect.error == RuntimeProviderError::ContextMismatch,
        "workspace scope cannot inspect another workspace's local runtime instance");

    auto invalid_restart = dispatch_local_mutation(
        "local-workspace-restart-after-destroy", "workspace.runtime.start",
        StartRequest{}, local_instance_id, 2);
    ok &= Expect(invalid_restart.has_value() &&
        invalid_restart->error == RuntimeProviderError::InvalidRequest,
        "destroyed local workspace cannot be restarted");

// Exercise the real product composition root, not only the coordinator component.
    sovereign::product::HostConfig host_config;
    host_config.data_root = coordinator_root / "host-data";
    host_config.source_root = std::filesystem::current_path();
    sovereign::product::SovereignHost host(host_config);
    const bool host_opened = host.Open();
    ok &= Expect(host_opened, "open SovereignHost composition root");
    if (host_opened)
    {
        auto host_provider = std::make_shared<TestOnlyWorkspaceRuntimeProvider>(key_pair);
        auto host_trust_store = std::make_shared<SqliteProviderTrustStore>(
            (coordinator_root / "host-provider-trust.sqlite").string());
        auto host_replay_guard = std::make_shared<SqliteProviderReceiptReplayGuard>(
            (coordinator_root / "host-provider-replay.sqlite").string());
        ok &= Expect(host_trust_store->Ready() && host_replay_guard->Ready(),
            "open durable Core provider trust and replay databases for activation test");
        ok &= Expect(host.ConfigureWorkspaceRuntimeTrustStore(
            host_trust_store, coordinator_test_policy),
            "configure Core-owned provider trust registry before provider session setup");
        const auto host_id = host.CoreHostId();
        ok &= Expect(host_id.size() == 32, "SovereignHost creates a persistent 128-bit host identity");
        const auto host_now = NowUnix() + 5;
        auto host_trust_decision = host.Governance().RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            "workspace.runtime.provider.trust", "Trust the exact test provider signing key",
            ProviderKeyTrustEvidenceRef(public_key));
        ok &= Expect(host_trust_decision.Ok(), "create Governance request for provider key enrollment");
        if (host_trust_decision.Ok())
        {
            ok &= Expect(host.Governance().Approve(owner, sovereign::governance::GovernanceRole::Owner,
                host_trust_decision.value, "owner approved provider key enrollment").Ok(),
                "owner approves provider key enrollment");
            ok &= Expect(host.TrustWorkspaceRuntimeProviderKey(
                requester, host_trust_decision.value, public_key, host_now) ==
                RuntimeProviderError::CapabilityDenied,
                "provider key enrollment is blocked while trust capability remains locked");
            ok &= Expect(host.Capabilities().SetLockState("workspace.runtime.trust",
                sovereign::capability::CapabilityLockState::Unlocked).Ok(),
                "owner unlocks provider trust capability");
            ok &= Expect(host.Capabilities().SetEnabled("workspace.runtime.trust", true).Ok(),
                "owner enables provider trust capability");
            ok &= Expect(host.TrustWorkspaceRuntimeProviderKey(
                requester, host_trust_decision.value, public_key, host_now) == RuntimeProviderError::Ok,
                "SovereignHost enrolls exact provider key after Governance and CapabilityGate approval");
        }
        ProviderPublicKey enrolled_key;
        ok &= Expect(host_trust_store->Resolve(public_key.provider_id, public_key.key_id, enrolled_key),
            "owner-approved provider key is available to receipt verification");

        const auto host_descriptor = host_provider->InspectProvider();
        const auto descriptor_pin_evidence = ProviderDescriptorPinEvidenceRef(host_descriptor);
        auto descriptor_pin_decision = host.Governance().RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            "workspace.runtime.provider.descriptor.pin",
            "Pin the exact provider runtime descriptor", descriptor_pin_evidence);
        ok &= Expect(descriptor_pin_decision.Ok(), "create Governance request for provider descriptor pinning");
        if (descriptor_pin_decision.Ok())
        {
            ok &= Expect(host.Governance().Approve(owner, sovereign::governance::GovernanceRole::Owner,
                descriptor_pin_decision.value, "owner approved exact provider descriptor").Ok(),
                "owner approves provider descriptor pinning");
            ok &= Expect(host.PinWorkspaceRuntimeProviderDescriptor(
                requester, descriptor_pin_decision.value, host_descriptor, host_now) == RuntimeProviderError::Ok,
                "SovereignHost persists exact owner-approved provider descriptor");
        }
        ProviderDescriptor pinned_descriptor;
        std::string pinned_descriptor_digest;
        ok &= Expect(host_trust_store->ResolveDescriptor(public_key.provider_id,
            pinned_descriptor, pinned_descriptor_digest) &&
            pinned_descriptor_digest == ProviderDescriptorDigest(host_descriptor),
            "Core trust registry resolves the exact owner-pinned provider descriptor");

        ProviderSessionAuthority session_authority(host.Audit());
        auto bad_signature_provider = std::make_shared<TestOnlyWorkspaceRuntimeProvider>(key_pair);
        bad_signature_provider->TamperHandshakeSignature();
        const auto bad_signature = session_authority.Establish(*bad_signature_provider,
            bad_signature_provider->InspectProvider(), host_id, *host_trust_store,
            host_now, 300, coordinator_test_policy);
        ok &= Expect(bad_signature.error == RuntimeProviderError::SignatureInvalid,
            "provider handshake rejects an invalid Ed25519 challenge signature");

        auto bad_nonce_provider = std::make_shared<TestOnlyWorkspaceRuntimeProvider>(key_pair);
        bad_nonce_provider->TamperHandshakeNonce();
        const auto bad_nonce = session_authority.Establish(*bad_nonce_provider,
            bad_nonce_provider->InspectProvider(), host_id, *host_trust_store,
            host_now, 300, coordinator_test_policy);
        ok &= Expect(bad_nonce.error == RuntimeProviderError::ContextMismatch,
            "provider handshake rejects a mismatched challenge nonce");

        auto bad_descriptor_provider = std::make_shared<TestOnlyWorkspaceRuntimeProvider>(key_pair);
        bad_descriptor_provider->TamperHandshakeDescriptor();
        const auto bad_descriptor = session_authority.Establish(*bad_descriptor_provider,
            bad_descriptor_provider->InspectProvider(), host_id, *host_trust_store,
            host_now, 300, coordinator_test_policy);
        ok &= Expect(bad_descriptor.error == RuntimeProviderError::ContextMismatch,
            "provider handshake rejects a descriptor changed after the challenge");

        auto expired_provider = std::make_shared<TestOnlyWorkspaceRuntimeProvider>(key_pair);
        expired_provider->TamperHandshakeExpiry();
        const auto expired_session = session_authority.Establish(*expired_provider,
            expired_provider->InspectProvider(), host_id, *host_trust_store,
            host_now, 300, coordinator_test_policy);
        ok &= Expect(expired_session.error == RuntimeProviderError::TimestampInvalid,
            "provider handshake rejects a response outside its challenge validity window");

        TestTrustStore unknown_key_store;
        const auto unknown_key = session_authority.Establish(*host_provider,
            host_provider->InspectProvider(), host_id, unknown_key_store,
            host_now, 300, coordinator_test_policy);
        ok &= Expect(unknown_key.error == RuntimeProviderError::UnknownProviderKey,
            "provider handshake rejects keys absent from the owner-controlled trust registry");

        const auto activation_catalog_digest = host_provider->ActivationCatalogDigest();
        auto activation_decision = host.RequestWorkspaceRuntimeProviderActivation(
            requester, sovereign::governance::GovernanceRole::Operator,
            host_descriptor.provider_id, public_key.key_id, activation_catalog_digest,
            "Activate the exact pinned runtime provider and catalog");
        ok &= Expect(activation_decision.Ok(), "Core creates an evidence-bound Owner decision for provider activation");
        if (activation_decision.Ok())
        {
            ok &= Expect(host.Governance().Approve(owner, sovereign::governance::GovernanceRole::Owner,
                activation_decision.value, "owner approved provider activation binding").Ok(),
                "Owner approves the exact provider/key/descriptor/catalog activation binding");
            ok &= Expect(!host.ConfigureWorkspaceRuntime(
                host_provider, host_replay_guard, host_now, 300, coordinator_test_policy),
                "provider session configuration is denied without a one-time activation permit");
            ok &= Expect(host.AuthorizeWorkspaceRuntimeProviderActivation(
                requester, activation_decision.value, host_descriptor.provider_id, public_key.key_id,
                ProviderDescriptorDigest(host_descriptor), activation_catalog_digest, host_now) ==
                RuntimeProviderError::CapabilityDenied,
                "activation remains blocked while its dedicated capability is locked");
            ok &= Expect(host.Capabilities().SetLockState("workspace.runtime.activate",
                sovereign::capability::CapabilityLockState::Unlocked).Ok(),
                "Owner unlocks the dedicated provider activation capability");
            ok &= Expect(host.Capabilities().SetEnabled("workspace.runtime.activate", true).Ok(),
                "Owner enables the dedicated provider activation capability");
            auto activation_rule = sovereign::governance::DefaultGovernanceRule(
                "workspace.runtime.provider.activate");
            activation_rule.allow_auto_approval = true;
            host.Governance().SetRule(activation_rule);
            ok &= Expect(host.AuthorizeWorkspaceRuntimeProviderActivation(
                requester, activation_decision.value, host_descriptor.provider_id, public_key.key_id,
                ProviderDescriptorDigest(host_descriptor), activation_catalog_digest, host_now) ==
                RuntimeProviderError::GovernanceDenied,
                "activation is rejected whenever its governance rule permits auto-approval");
            host.Governance().SetRule(sovereign::governance::DefaultGovernanceRule(
                "workspace.runtime.provider.activate"));
            ok &= Expect(host.AuthorizeWorkspaceRuntimeProviderActivation(
                requester, activation_decision.value, host_descriptor.provider_id, public_key.key_id,
                ProviderDescriptorDigest(host_descriptor), "sha256:" + std::string(64, 'd'), host_now) ==
                RuntimeProviderError::GovernanceDenied,
                "activation approval cannot be replayed against a different catalog digest");
            ok &= Expect(host.AuthorizeWorkspaceRuntimeProviderActivation(
                requester, activation_decision.value, host_descriptor.provider_id, public_key.key_id,
                ProviderDescriptorDigest(host_descriptor), activation_catalog_digest, host_now) ==
                RuntimeProviderError::Ok,
                "Core authorizes only the exact Owner-approved provider/key/descriptor/catalog tuple");
            ok &= Expect(!host.ConfigureWorkspaceRuntime(
                bad_signature_provider, host_replay_guard, host_now, 300, coordinator_test_policy),
                "invalid provider handshake fails activation and consumes the one-time permit");
            ok &= Expect(!host.WorkspaceRuntimeActive(),
                "failed provider handshake leaves no active runtime session");
            ok &= Expect(!host.ConfigureWorkspaceRuntime(
                host_provider, host_replay_guard, host_now, 300, coordinator_test_policy),
                "a consumed activation permit cannot be replayed after handshake failure");
            ok &= Expect(host.AuthorizeWorkspaceRuntimeProviderActivation(
                requester, activation_decision.value, host_descriptor.provider_id, public_key.key_id,
                ProviderDescriptorDigest(host_descriptor), activation_catalog_digest, host_now) ==
                RuntimeProviderError::Ok,
                "retry requires a fresh explicit Core authorization using the Owner-approved decision");
            ok &= Expect(host.ConfigureWorkspaceRuntime(
                host_provider, host_replay_guard, host_now, 300, coordinator_test_policy),
                "configure provider only after consuming a fresh one-time Owner activation permit and verifying its signed handshake");
        }
        ok &= Expect(host.WorkspaceRuntimeActive() &&
            host.WorkspaceRuntimeSessionId() == host_provider->LastHandshakeSessionId(),
            "successful activation exposes only the authenticated session identity");
        ProviderSessionRecord active_host_session;
        ok &= Expect(host_trust_store->ResolveSession(host_provider->LastHandshakeSessionId(),
            active_host_session) && active_host_session.revoked_at_unix == 0 &&
            active_host_session.core_host_id == host_id &&
            active_host_session.provider_version == host_descriptor.provider_version,
            "Core persists the authenticated provider session lease bound to host and descriptor version");

        ok &= Expect(host.Capabilities().SetLockState("workspace.runtime.manage",
            sovereign::capability::CapabilityLockState::Unlocked).Ok(),
            "unlock workspace management capability through SovereignHost");
        ok &= Expect(host.Capabilities().SetEnabled("workspace.runtime.manage", true).Ok(),
            "enable workspace management capability through SovereignHost");
        auto host_context = MakeContext(host_now, "host-composition-provision");
        host_context.core_host_id = host.CoreHostId();
        host_context.issued_at_unix = host_now;
        RuntimeRequestPayload host_payload = ProvisionRequest{"engineering-profile"};
        const auto host_evidence = RuntimeAuthorizationEvidenceRef(host_context, host_payload);
        auto host_decision = host.Governance().RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            "workspace.runtime.provision", "Provision from SovereignHost", host_evidence);
        ok &= Expect(host_decision.Ok(), "create host-owned Governance request");
        if (host_decision.Ok())
        {
            ok &= Expect(host.Governance().Approve(owner, sovereign::governance::GovernanceRole::Owner,
                host_decision.value, "owner approved host dispatch").Ok(),
                "owner approves host-owned Governance request");
            auto host_dispatch = host.DispatchWorkspaceRuntime(
                requester, host_decision.value, host_context, host_payload, host_now);
            ok &= Expect(host_dispatch.Ok() && host_dispatch.receipt.runtime_instance_id == "test-instance-001",
                "SovereignHost dispatches through Core-owned coordinator");
        }
        ProviderPublicKey replacement_key = public_key;
        replacement_key.key_id = "test-ed25519-key-rotated";
        replacement_key.ed25519_public_key[0] ^= 0x5aU;
        const auto rotation_evidence = ProviderKeyRotationEvidenceRef(
            public_key.provider_id, public_key.key_id, replacement_key);
        auto rotation_decision = host.Governance().RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            "workspace.runtime.provider.rotate", "Rotate the provider signing key", rotation_evidence);
        ok &= Expect(rotation_decision.Ok(), "create Governance request for provider key rotation");
        if (rotation_decision.Ok())
        {
            ok &= Expect(host.Governance().Approve(owner, sovereign::governance::GovernanceRole::Owner,
                rotation_decision.value, "owner approved provider key rotation").Ok(),
                "owner approves provider key rotation");
            ok &= Expect(host.RotateWorkspaceRuntimeProviderKey(requester, rotation_decision.value,
                public_key.provider_id, public_key.key_id, replacement_key, host_now) == RuntimeProviderError::Ok,
                "SovereignHost rotates provider key only after exact owner approval");
        }
        ProviderPublicKey revoked_key;
        ok &= Expect(!host_trust_store->Resolve(public_key.provider_id, public_key.key_id, revoked_key) &&
            host_trust_store->Resolve(replacement_key.provider_id, replacement_key.key_id, revoked_key),
            "key rotation revokes the prior key and activates the replacement");
        auto dispatch_after_key_rotation = host.DispatchWorkspaceRuntime(
            requester, host_decision.value, host_context, host_payload, host_now);
        ok &= Expect(dispatch_after_key_rotation.error == RuntimeProviderError::UnknownProviderKey,
            "existing runtime session is denied immediately after its signing key is rotated");

        const auto revoke_evidence = ProviderKeyRevocationEvidenceRef(
            replacement_key.provider_id, replacement_key.key_id);
        auto revoke_decision = host.Governance().RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            "workspace.runtime.provider.revoke", "Revoke the replacement provider signing key", revoke_evidence);
        ok &= Expect(revoke_decision.Ok(), "create Governance request for provider key revocation");
        if (revoke_decision.Ok())
        {
            ok &= Expect(host.Governance().Approve(owner, sovereign::governance::GovernanceRole::Owner,
                revoke_decision.value, "owner approved provider key revocation").Ok(),
                "owner approves provider key revocation");
            ok &= Expect(host.RevokeWorkspaceRuntimeProviderKey(requester, revoke_decision.value,
                replacement_key.provider_id, replacement_key.key_id, host_now) == RuntimeProviderError::Ok,
                "SovereignHost revokes provider key only after exact owner approval");
        }
        ok &= Expect(!host_trust_store->Resolve(replacement_key.provider_id, replacement_key.key_id, revoked_key),
            "revoked provider key can no longer verify receipts");

        const auto host_session_id = host_provider->LastHandshakeSessionId();
        const auto session_revoke_evidence = ProviderSessionRevocationEvidenceRef(
            host_descriptor.provider_id, host_session_id);
        auto session_revoke_decision = host.Governance().RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            "workspace.runtime.provider.session.revoke",
            "Revoke the active provider session lease", session_revoke_evidence);
        ok &= Expect(session_revoke_decision.Ok(), "create Governance request for provider session revocation");
        if (session_revoke_decision.Ok())
        {
            ok &= Expect(host.Governance().Approve(owner, sovereign::governance::GovernanceRole::Owner,
                session_revoke_decision.value, "owner approved provider session revocation").Ok(),
                "owner approves provider session revocation");
            ok &= Expect(host.RevokeWorkspaceRuntimeSession(requester, session_revoke_decision.value,
                host_descriptor.provider_id, host_session_id, host_now) == RuntimeProviderError::Ok,
                "SovereignHost revokes the exact active session lease after Owner approval");
        }
        ProviderSessionRecord revoked_host_session;
        ok &= Expect(host_trust_store->ResolveSession(
            host_session_id, revoked_host_session) &&
            revoked_host_session.revoked_at_unix == host_now,
            "Owner-approved session revocation is persisted in the Core session registry");
        auto dispatch_after_session_revoke = host.DispatchWorkspaceRuntime(
            requester, host_decision.value, host_context, host_payload, host_now);
        ok &= Expect(dispatch_after_session_revoke.error == RuntimeProviderError::SessionRevoked,
            "existing runtime coordinator fails closed immediately after session revocation");

        const auto old_descriptor_digest = ProviderDescriptorDigest(host_descriptor);
        auto replacement_descriptor = host_descriptor;
        replacement_descriptor.provider_version = "0.2.0";
        const auto descriptor_replace_evidence = ProviderDescriptorRotationEvidenceRef(
            host_descriptor.provider_id, old_descriptor_digest, replacement_descriptor);
        auto descriptor_replace_decision = host.Governance().RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            "workspace.runtime.provider.descriptor.replace",
            "Replace the provider descriptor with the exact reviewed version",
            descriptor_replace_evidence);
        ok &= Expect(descriptor_replace_decision.Ok(), "create Governance request for descriptor replacement");
        if (descriptor_replace_decision.Ok())
        {
            ok &= Expect(host.Governance().Approve(owner, sovereign::governance::GovernanceRole::Owner,
                descriptor_replace_decision.value, "owner approved descriptor replacement").Ok(),
                "owner approves exact descriptor replacement");
            ok &= Expect(host.ReplaceWorkspaceRuntimeProviderDescriptor(requester,
                descriptor_replace_decision.value, host_descriptor.provider_id,
                old_descriptor_digest, replacement_descriptor, host_now) == RuntimeProviderError::Ok,
                "SovereignHost replaces provider descriptor only after exact Owner approval");
        }
        auto dispatch_after_descriptor_replace = host.DispatchWorkspaceRuntime(
            requester, host_decision.value, host_context, host_payload, host_now);
        ok &= Expect(dispatch_after_descriptor_replace.error == RuntimeProviderError::ProviderDescriptorMismatch,
            "existing coordinator fails closed after the pinned provider descriptor changes");

        const auto replacement_descriptor_digest = ProviderDescriptorDigest(replacement_descriptor);
        const auto descriptor_revoke_evidence = ProviderDescriptorRevocationEvidenceRef(
            host_descriptor.provider_id, replacement_descriptor_digest);
        auto descriptor_revoke_decision = host.Governance().RequestDecision(
            requester, sovereign::governance::GovernanceRole::Operator,
            "workspace.runtime.provider.descriptor.revoke",
            "Revoke the provider descriptor pin", descriptor_revoke_evidence);
        ok &= Expect(descriptor_revoke_decision.Ok(), "create Governance request for descriptor revocation");
        if (descriptor_revoke_decision.Ok())
        {
            ok &= Expect(host.Governance().Approve(owner, sovereign::governance::GovernanceRole::Owner,
                descriptor_revoke_decision.value, "owner approved descriptor revocation").Ok(),
                "owner approves provider descriptor revocation");
            ok &= Expect(host.RevokeWorkspaceRuntimeProviderDescriptor(requester,
                descriptor_revoke_decision.value, host_descriptor.provider_id,
                replacement_descriptor_digest, host_now) == RuntimeProviderError::Ok,
                "SovereignHost revokes provider descriptor only after exact Owner approval");
        }
        ok &= Expect(!host_trust_store->ResolveDescriptor(host_descriptor.provider_id,
            pinned_descriptor, pinned_descriptor_digest),
            "revoked provider descriptor cannot be resolved for new sessions");
        auto dispatch_after_descriptor_revoke = host.DispatchWorkspaceRuntime(
            requester, host_decision.value, host_context, host_payload, host_now);
        ok &= Expect(dispatch_after_descriptor_revoke.error == RuntimeProviderError::ProviderDescriptorMismatch,
            "existing runtime dispatch remains blocked after descriptor revocation");

        const auto host_audit_chain = host.Audit().VerifyChain();
        ok &= Expect(host_audit_chain.Ok() && host_audit_chain.value,
            "SovereignHost audit chain records runtime dispatch");
        host.Close();
        ok &= Expect(host.Open() && host.CoreHostId() == host_id,
            "Core host identity survives close and reopen");
        host.Close();
    }

    coordinator_audit.Close();
    {
        std::ofstream tamper(coordinator_root / "audit" / "audit.dat", std::ios::app);
        tamper << "tampered-audit-record\n";
    }
    ok &= Expect(coordinator_audit.Open(coordinator_root / "audit") == sovereign::audit::AuditError::IntegrityFailure,
        "audit log refuses to reopen after raw data tampering");
    const auto submits_before_audit_failure = coordinator_provider.SubmitCount();
    WorkspaceRuntimeCoordinator tampered_audit_coordinator(
        governance_service, capability_gate, coordinator_provider, coordinator_descriptor, session,
        coordinator_trust_store, coordinator_replay_guard, coordinator_audit, coordinator_test_policy);
    auto audit_corrupt_dispatch = tampered_audit_coordinator.Dispatch(
        requester, std::nullopt, inspect_context, InspectInstanceRequest{}, coordinator_now);
    ok &= Expect(audit_corrupt_dispatch.error == RuntimeProviderError::AuditUnavailable &&
        coordinator_provider.SubmitCount() == submits_before_audit_failure,
        "corrupt audit chain blocks dispatch before provider submission");

    coordinator_audit.Close();
    governance_service.Close();
    capability_registry.Close();
    std::filesystem::remove_all(coordinator_root, coordinator_fs_error);

    if (!ok)
        return 1;
    std::cout << "workspace_runtime_provider_smoke_test: PASS (Ed25519 receipts and handshake, durable session leases/revocation, Owner-governed key and descriptor lifecycle, per-dispatch trust checks, request-bound dispatch, and audit fail-closed)\n";
    return 0;
}
