#include "provider_persistence.hpp"

#include <array>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>
#include <sqlite3.h>

using namespace sovereign::workspace_runtime;

namespace
{
bool Expect(bool condition, const char* message)
{
    if (!condition)
        std::cerr << "FAIL: " << message << '\n';
    return condition;
}

ProviderPublicKey MakeKey(const std::string& provider, const std::string& id, std::uint8_t seed)
{
    ProviderPublicKey key;
    key.provider_id = provider;
    key.key_id = id;
    key.ed25519_public_key.fill(seed);
    return key;
}
}

int main()
{
    char directory_template[] = "/tmp/sovereign-provider-store-XXXXXX";
    char* directory = mkdtemp(directory_template);
    if (directory == nullptr)
        return 1;
    const std::filesystem::path root(directory);
    const auto database = (root / "provider-trust.sqlite").string();
    bool ok = true;
    const auto first_key = MakeKey("provider.test", "key-1", 0x11);
    const auto second_key = MakeKey("provider.test", "key-2", 0x22);
    ProviderDescriptor descriptor;
    descriptor.provider_id = "provider.test";
    descriptor.provider_version = "1.0.0";
    descriptor.protocol_version = 1;
    descriptor.supported_substrates = {"container"};
    descriptor.supported_operations = {RuntimeOperation::Provision, RuntimeOperation::InspectInstance};
    ProviderSession session;
    session.provider_id = "provider.test";
    session.provider_version = "1.0.0";
    session.core_host_id = "00112233445566778899aabbccddeeff";
    session.session_id = "ffeeddccbbaa99887766554433221100";
    session.session_nonce = std::string(64, 'a');
    session.signing_key_id = "key-2";
    session.issued_at_unix = 90;
    session.expires_at_unix = 390;

    {
        SqliteProviderTrustStore store(database);
        ok &= Expect(store.Ready() && store.Durable(), "SQLite trust store opens as durable");
        ok &= Expect(store.TrustKey(first_key), "owner-pinned key is persisted");
        ok &= Expect(store.RegisterSession(session),
            "Core-issued provider session lease is durably registered");
        ok &= Expect(!store.RegisterSession(session),
            "duplicate provider session IDs cannot be registered");
        ok &= Expect(store.PinDescriptor(descriptor, 50),
            "Owner-pinned provider descriptor is persisted in the trust registry");
        ProviderDescriptor resolved_descriptor;
        std::string descriptor_digest;
        ok &= Expect(store.ResolveDescriptor("provider.test", resolved_descriptor, descriptor_digest) &&
            resolved_descriptor.provider_version == "1.0.0" &&
            descriptor_digest == ProviderDescriptorDigest(descriptor),
            "provider descriptor resolves with a verified canonical digest");
        ProviderPublicKey resolved;
        ok &= Expect(store.Resolve(first_key.provider_id, first_key.key_id, resolved) &&
            resolved.ed25519_public_key == first_key.ed25519_public_key,
            "trusted key resolves from durable storage");
    }
    {
        SqliteProviderTrustStore store(database);
        ProviderPublicKey resolved;
        ok &= Expect(store.Ready() && store.Resolve(first_key.provider_id, first_key.key_id, resolved),
            "trusted key survives store destruction and reconstruction");
        ProviderSessionRecord session_record;
        ok &= Expect(store.ResolveSession(session.session_id, session_record) &&
            session_record.provider_id == session.provider_id &&
            session_record.provider_version == session.provider_version &&
            session_record.core_host_id == session.core_host_id &&
            session_record.signing_key_id == session.signing_key_id &&
            session_record.session_nonce_digest == ProviderSessionNonceDigest(session),
            "provider session lease survives trust-store restart with nonce digest and host binding");
        ok &= Expect(store.RevokeSession(session.provider_id, session.session_id, 120) &&
            store.ResolveSession(session.session_id, session_record) &&
            session_record.revoked_at_unix == 120 &&
            !store.RevokeSession(session.provider_id, session.session_id, 121),
            "provider session revocation persists and cannot be replayed");
        ProviderDescriptor resolved_descriptor;
        std::string current_digest;
        ok &= Expect(store.ResolveDescriptor("provider.test", resolved_descriptor, current_digest) &&
            resolved_descriptor.provider_version == "1.0.0",
            "owner-pinned descriptor survives store destruction and reconstruction");
        auto replacement_descriptor = descriptor;
        replacement_descriptor.provider_version = "2.0.0";
        ok &= Expect(!store.ReplaceDescriptor("provider.test", "sha256:wrong", replacement_descriptor, 60),
            "descriptor replacement rejects a stale expected digest");
        ok &= Expect(store.ReplaceDescriptor("provider.test", current_digest, replacement_descriptor, 60),
            "descriptor replacement uses compare-and-swap against the exact current digest");
        ok &= Expect(store.ResolveDescriptor("provider.test", resolved_descriptor, current_digest) &&
            resolved_descriptor.provider_version == "2.0.0" &&
            current_digest == ProviderDescriptorDigest(replacement_descriptor),
            "replacement descriptor and generation are durably visible");
        ok &= Expect(!store.PinDescriptor(replacement_descriptor, 65),
            "active descriptor cannot be pinned twice");
        ok &= Expect(store.RevokeDescriptor("provider.test", current_digest, 70) &&
            !store.ResolveDescriptor("provider.test", resolved_descriptor, current_digest),
            "descriptor revocation immediately prevents future resolution");
        ok &= Expect(store.PinDescriptor(replacement_descriptor, 80) &&
            store.ResolveDescriptor("provider.test", resolved_descriptor, current_digest) &&
            resolved_descriptor.provider_version == "2.0.0",
            "explicit Owner re-approval can re-enroll a previously revoked provider descriptor");
        ok &= Expect(store.RotateKey("provider.test", "key-1", second_key, 100),
            "key rotation atomically installs replacement and revokes predecessor");
        ok &= Expect(!store.Resolve("provider.test", "key-1", resolved) &&
            store.Resolve("provider.test", "key-2", resolved),
            "rotation rejects old key and resolves replacement");
        ok &= Expect(store.RevokeKey("provider.test", "key-2", 200) &&
            !store.Resolve("provider.test", "key-2", resolved),
            "owner revocation is durable and immediately rejects key");
    }

    {
        sqlite3* legacy_database = nullptr;
        ok &= Expect(sqlite3_open(database.c_str(), &legacy_database) == SQLITE_OK,
            "open trust database for legacy schema migration fixture");
        if (legacy_database != nullptr)
        {
            const bool downgraded = sqlite3_exec(legacy_database,
                "DROP TABLE IF EXISTS provider_descriptors; DROP TABLE IF EXISTS provider_sessions; "
                "PRAGMA user_version=1;",
                nullptr, nullptr, nullptr) == SQLITE_OK;
            ok &= Expect(downgraded, "prepare schema-v1 provider trust database");
            sqlite3_close(legacy_database);
        }
        SqliteProviderTrustStore migrated_store(database);
        ok &= Expect(migrated_store.Ready() && migrated_store.Durable(),
            "existing schema-v1 trust database migrates to descriptor registry schema-v2");
        ok &= Expect(migrated_store.PinDescriptor(descriptor, 80) &&
            migrated_store.RegisterSession(session),
            "schema-v1 to v3 migration enables durable provider descriptor and session registries");
    }

    ProviderReceipt receipt;
    receipt.provider_id = "provider.test";
    receipt.provider_session_id = "session-1";
    receipt.core_nonce = "nonce-1";
    receipt.request_id = "request-1";
    receipt.idempotency_key = "idempotency-1";
    receipt.provider_sequence = 1;
    {
        SqliteProviderReceiptReplayGuard guard(database);
        ok &= Expect(guard.Ready() && guard.Durable(), "SQLite replay guard opens as durable");
        ok &= Expect(guard.Accept(receipt) == RuntimeProviderError::Ok,
            "first authenticated receipt is committed");
    }
    {
        SqliteProviderReceiptReplayGuard guard(database);
        ok &= Expect(guard.Ready() && guard.Accept(receipt) == RuntimeProviderError::ReplayDetected,
            "nonce replay is rejected after process restart");
        auto sequence_regression = receipt;
        sequence_regression.core_nonce = "nonce-2";
        sequence_regression.request_id = "request-2";
        sequence_regression.idempotency_key = "idempotency-2";
        ok &= Expect(guard.Accept(sequence_regression) == RuntimeProviderError::SequenceRegression,
            "provider sequence regression is rejected after restart");
        auto idempotency_reuse = receipt;
        idempotency_reuse.core_nonce = "nonce-3";
        idempotency_reuse.request_id = "request-3";
        idempotency_reuse.provider_sequence = 2;
        ok &= Expect(guard.Accept(idempotency_reuse) == RuntimeProviderError::ReplayDetected,
            "idempotency reuse is rejected across restarts");
        auto request_reuse = receipt;
        request_reuse.core_nonce = "nonce-4";
        request_reuse.idempotency_key = "idempotency-4";
        request_reuse.provider_sequence = 2;
        ok &= Expect(guard.Accept(request_reuse) == RuntimeProviderError::ReplayDetected,
            "request ID reuse is rejected across restarts");
        auto next = receipt;
        next.core_nonce = "nonce-5";
        next.request_id = "request-5";
        next.idempotency_key = "idempotency-5";
        next.provider_sequence = 2;
        ok &= Expect(guard.Accept(next) == RuntimeProviderError::Ok,
            "fresh sequence and replay identifiers are accepted");
    }

    auto concurrent_receipt = receipt;
    concurrent_receipt.provider_session_id = "session-concurrent";
    concurrent_receipt.core_nonce = "nonce-concurrent";
    concurrent_receipt.request_id = "request-concurrent";
    concurrent_receipt.idempotency_key = "idempotency-concurrent";
    std::atomic<int> accepted{0};
    std::atomic<int> replayed{0};
    {
        SqliteProviderReceiptReplayGuard first(database);
        SqliteProviderReceiptReplayGuard second(database);
        std::thread left([&] {
            const auto result = first.Accept(concurrent_receipt);
            if (result == RuntimeProviderError::Ok) ++accepted;
            if (result == RuntimeProviderError::ReplayDetected) ++replayed;
        });
        std::thread right([&] {
            const auto result = second.Accept(concurrent_receipt);
            if (result == RuntimeProviderError::Ok) ++accepted;
            if (result == RuntimeProviderError::ReplayDetected) ++replayed;
        });
        left.join();
        right.join();
    }
    ok &= Expect(accepted == 1 && replayed == 1,
        "concurrent independent Core connections atomically admit exactly one receipt");

    const auto unsafe_directory = root / "unsafe";
    std::filesystem::create_directory(unsafe_directory);
    chmod(unsafe_directory.c_str(), 0777);
    SqliteProviderTrustStore unsafe_store((unsafe_directory / "provider.sqlite").string());
    ok &= Expect(!unsafe_store.Ready() && !unsafe_store.Durable(),
        "world/group-writable parent directory is rejected");
    const auto symlink_path = (root / "provider-link.sqlite").string();
    ok &= Expect(symlink(database.c_str(), symlink_path.c_str()) == 0,
        "create symlink fixture");
    SqliteProviderTrustStore symlink_store(symlink_path);
    ok &= Expect(!symlink_store.Ready() && !symlink_store.Durable(),
        "database symlink is rejected rather than followed");

    struct stat metadata {};
    ok &= Expect(stat(database.c_str(), &metadata) == 0 && (metadata.st_mode & 0077) == 0,
        "durable database file is owner-only (0600)");
    std::filesystem::remove_all(root);
    if (!ok)
        return 1;
    std::cout << "workspace_runtime_persistence_smoke_test: PASS (durable key, descriptor, and session registries; owner rotation/revocation; schema migration; replay ledger; restart recovery; and file permissions)\n";
    return 0;
}
