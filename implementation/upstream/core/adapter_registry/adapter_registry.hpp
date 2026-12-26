#pragma once

#include "../adapters/adapter_contract.hpp"
#include "../audit/audit_log.hpp"
#include "../capability/capability_gate.hpp"
#include "../common/principal_id.hpp"
#include "../governance/governance_service.hpp"
#include "../observability/metric_store.hpp"

#include <expected>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct sqlite3;

namespace sovereign::adapter_registry
{

using adapters::AdapterDescriptor;
using adapters::AdapterError;
using adapters::AdapterErrorCode;
using adapters::AdapterHealthReport;
using adapters::AdapterKind;
using adapters::AdapterProvider;
using adapters::AdapterRevocationState;
using adapters::AdapterScope;
using adapters::AdapterTrustRecord;

struct AdapterTrustHistoryEvent
{
    std::string adapter_id;
    std::uint64_t generation{0};
    std::string action;
    std::string previous_descriptor_sha256;
    std::string current_descriptor_sha256;
    AdapterRevocationState revocation{AdapterRevocationState::Unknown};
    std::string owner_decision_ref;
    std::uint64_t occurred_at_unix_seconds{0};
};

class SqliteAdapterTrustStore final : public adapters::AdapterTrustRegistry
{
public:
    explicit SqliteAdapterTrustStore(const std::string& database_path);
    ~SqliteAdapterTrustStore() override;

    SqliteAdapterTrustStore(const SqliteAdapterTrustStore&) = delete;
    SqliteAdapterTrustStore& operator=(const SqliteAdapterTrustStore&) = delete;

    [[nodiscard]] bool Ready() const noexcept;
    [[nodiscard]] bool Durable() const noexcept override;

    [[nodiscard]] std::expected<AdapterTrustRecord, AdapterError>
    Resolve(const std::string& adapter_id) const override;
    [[nodiscard]] std::expected<std::vector<AdapterTrustRecord>, AdapterError>
    List() const override;
    [[nodiscard]] std::expected<std::vector<AdapterTrustHistoryEvent>, AdapterError>
    History(const std::string& adapter_id) const;

private:
    friend class AdapterTrustManager;

    // Mutations are private to the Core trust manager; callers receive only the
    // read-only AdapterTrustRegistry surface.
    [[nodiscard]] bool Enroll(
        const AdapterTrustRecord& record,
        std::uint64_t now_unix_seconds);
    [[nodiscard]] bool Replace(
        const std::string& adapter_id,
        std::uint64_t expected_generation,
        const std::string& expected_descriptor_sha256,
        const AdapterTrustRecord& replacement,
        std::uint64_t now_unix_seconds);
    [[nodiscard]] bool SetRevocation(
        const std::string& adapter_id,
        std::uint64_t expected_generation,
        const std::string& expected_descriptor_sha256,
        AdapterRevocationState state,
        const std::string& owner_decision_ref,
        std::uint64_t now_unix_seconds);

    sqlite3* database_{nullptr};
    mutable std::mutex mutex_;
    bool ready_{false};
};

[[nodiscard]] std::string AdapterTrustPinEvidenceRef(
    const AdapterDescriptor& descriptor);
[[nodiscard]] std::string AdapterTrustReplacementEvidenceRef(
    const std::string& adapter_id,
    std::uint64_t expected_generation,
    const std::string& expected_current_digest,
    const AdapterDescriptor& replacement);
[[nodiscard]] std::string AdapterTrustStateEvidenceRef(
    const std::string& adapter_id,
    std::uint64_t expected_generation,
    const std::string& expected_current_digest,
    AdapterRevocationState next_state);

class AdapterTrustManager
{
public:
    AdapterTrustManager(
        governance::GovernanceService& governance_service,
        capability::CapabilityGate& capability_gate,
        SqliteAdapterTrustStore& trust_store,
        audit::AuditLog& audit_log);

    [[nodiscard]] AdapterError PinDescriptor(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const AdapterDescriptor& descriptor,
        std::uint64_t now_unix_seconds);

    [[nodiscard]] AdapterError ReplaceDescriptor(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& adapter_id,
        const std::string& expected_current_digest,
        const AdapterDescriptor& replacement,
        std::uint64_t now_unix_seconds);

    [[nodiscard]] AdapterError Suspend(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& adapter_id,
        const std::string& expected_current_digest,
        std::uint64_t now_unix_seconds);

    [[nodiscard]] AdapterError Reinstate(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& adapter_id,
        const std::string& expected_current_digest,
        std::uint64_t now_unix_seconds);

    [[nodiscard]] AdapterError Revoke(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& adapter_id,
        const std::string& expected_current_digest,
        std::uint64_t now_unix_seconds);

private:
    [[nodiscard]] AdapterError Authorize(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& action,
        const std::string& evidence_ref,
        std::uint64_t now_unix_seconds,
        governance::Decision& decision);

    [[nodiscard]] AdapterError ChangeState(
        const ::sovereign::PrincipalId& actor,
        const governance::DecisionId& owner_decision,
        const std::string& adapter_id,
        const std::string& expected_current_digest,
        AdapterRevocationState next_state,
        const std::string& governance_action,
        const char* audit_action,
        std::uint64_t now_unix_seconds);

    [[nodiscard]] AdapterError AppendAudit(
        const ::sovereign::PrincipalId& actor,
        const char* action,
        const std::string& adapter_id,
        const std::string& detail);

    governance::GovernanceService& governance_;
    capability::CapabilityGate& capability_gate_;
    SqliteAdapterTrustStore& trust_store_;
    audit::AuditLog& audit_log_;
};

class AdapterProviderCatalog
{
public:
    [[nodiscard]] bool Register(std::shared_ptr<AdapterProvider> provider);
    [[nodiscard]] bool Unregister(const std::string& adapter_id);
    void Clear() noexcept;
    [[nodiscard]] std::vector<std::shared_ptr<AdapterProvider>> Snapshot() const;

private:
    struct Entry
    {
        std::string adapter_id;
        std::shared_ptr<AdapterProvider> provider;
    };
    mutable std::mutex mutex_;
    std::vector<Entry> providers_;
};

struct AdapterDiscoveryQuery
{
    AdapterKind kind{AdapterKind::HostPlatform};
    AdapterScope scope;
    std::string operation_id;
};

struct AdapterDiscoveryCandidate
{
    std::shared_ptr<AdapterProvider> provider;
    AdapterDescriptor descriptor;
    AdapterTrustRecord trust;
    AdapterHealthReport health;
    bool eligible{false};
    AdapterError reason;
};

class AdapterDiscoveryService
{
public:
    AdapterDiscoveryService(
        const AdapterProviderCatalog& catalog,
        const adapters::AdapterTrustRegistry& trust_registry,
        std::shared_ptr<observability::MetricStore> metrics = {},
        std::string metric_scope_id = "local");

    // Discovery is descriptive. It does not authorize, enroll, dispatch, or execute.
    [[nodiscard]] std::vector<AdapterDiscoveryCandidate> Discover(
        const AdapterDiscoveryQuery& query,
        std::uint64_t now_unix_seconds,
        bool allow_test_only = false) const;

    // Selection is deterministic only when exactly one trusted, healthy provider
    // matches. Ambiguity is surfaced instead of selecting by registration order.
    [[nodiscard]] std::expected<std::shared_ptr<AdapterProvider>, AdapterError>
    SelectUnique(
        const AdapterDiscoveryQuery& query,
        std::uint64_t now_unix_seconds,
        bool allow_test_only = false) const;

private:
    void PublishMetric(
        const std::string& metric_id,
        observability::MetricCategory category,
        observability::MetricKind kind,
        double value,
        const std::string& unit,
        observability::MetricScopeType scope_type,
        const std::string& scope_id,
        const std::string& provenance_ref) const noexcept;

    const AdapterProviderCatalog& catalog_;
    const adapters::AdapterTrustRegistry& trust_registry_;
    std::shared_ptr<observability::MetricStore> metrics_;
    std::string metric_scope_id_;
};

} // namespace sovereign::adapter_registry
