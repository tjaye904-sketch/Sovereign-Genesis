#include "sovereign_host.hpp"
#include "../common/secure_random.hpp"
#include "../workspace_runtime/hybrid_runtime_supervisor.hpp"
#include "../workspace/workspace_execution_manifest.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <string_view>
#include <iostream>
#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace sovereign::product
{
namespace
{
bool AcquireHostRestoreLock(const std::filesystem::path& data_root, int& fd)
{
#ifndef _WIN32
    const auto parent = data_root.parent_path().empty()
        ? std::filesystem::path(".") : data_root.parent_path();
    const auto lock_path = parent /
        ("." + data_root.filename().string() + ".sovereign-restore.lock");
    fd = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC,
        S_IRUSR | S_IWUSR);
    if (fd < 0)
        return false;
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_uid != ::geteuid() || (st.st_mode & 0022) != 0 ||
        ::flock(fd, LOCK_EX | LOCK_NB) != 0)
    {
        ::close(fd);
        fd = -1;
        return false;
    }
#else
    (void)data_root;
    fd = -1;
#endif
    return true;
}

bool IsCoreHostId(std::string_view value)
{
    if (value.size() != 32)
        return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::string HexBytes(const std::uint8_t* bytes, std::size_t size)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string result;
    result.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i)
    {
        result.push_back(kHex[bytes[i] >> 4]);
        result.push_back(kHex[bytes[i] & 0x0fU]);
    }
    return result;
}

std::string RandomHex(std::size_t byte_count)
{
    std::vector<std::uint8_t> bytes(byte_count);
    if (byte_count == 0 || !common::FillSecureRandomBytes(bytes))
        return {};
    return HexBytes(bytes.data(), bytes.size());
}

std::string HexCoreHostId(const std::array<unsigned char, 16>& bytes)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string result;
    result.reserve(32);
    for (const auto byte : bytes)
    {
        result.push_back(kHex[byte >> 4]);
        result.push_back(kHex[byte & 0x0fU]);
    }
    return result;
}

bool LoadOrCreateCoreHostId(const std::filesystem::path& root, std::string& result)
{
    const auto path = root / "core_host_id";
#ifndef _WIN32
    const auto read_existing = [&]() {
        const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0)
            return false;
        struct stat st{};
        if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid() ||
            (st.st_mode & 0022) != 0)
        {
            ::close(fd);
            return false;
        }
        char buffer[40]{};
        const auto count = ::read(fd, buffer, sizeof(buffer));
        char extra{};
        const auto extra_count = ::read(fd, &extra, 1);
        ::close(fd);
        if (count != 33 || extra_count != 0 || buffer[32] != '\n')
            return false;
        const std::string_view value(buffer, 32);
        if (!IsCoreHostId(value))
            return false;
        result.assign(value);
        return true;
    };

    if (std::filesystem::exists(path))
        return read_existing();

    std::array<unsigned char, 16> random{};
    if (!common::FillSecureRandomBytes(random))
        return false;
    const auto candidate = HexCoreHostId(random);
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
        S_IRUSR | S_IWUSR);
    if (fd < 0)
        return errno == EEXIST && read_existing();
    const std::string contents = candidate + "\n";
    std::size_t written = 0;
    while (written < contents.size())
    {
        const auto count = ::write(fd, contents.data() + written, contents.size() - written);
        if (count <= 0)
        {
            ::close(fd);
            ::unlink(path.c_str());
            return false;
        }
        written += static_cast<std::size_t>(count);
    }
    const bool synced = ::fsync(fd) == 0;
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed)
    {
        ::unlink(path.c_str());
        return false;
    }
    const int directory_fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory_fd < 0)
        return false;
    const bool directory_synced = ::fsync(directory_fd) == 0;
    ::close(directory_fd);
    if (!directory_synced)
    {
        ::unlink(path.c_str());
        return false;
    }
    result = candidate;
    return true;
#else
    if (std::filesystem::exists(path))
    {
        std::ifstream input(path);
        std::string value;
        if (!input || !std::getline(input, value) || !IsCoreHostId(value))
            return false;
        result = value;
        return true;
    }
    std::array<unsigned char, 16> random{};
    if (!common::FillSecureRandomBytes(random))
        return false;
    const auto candidate = HexCoreHostId(random);
    std::ofstream output(path, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!output)
        return false;
    output << candidate << '\n';
    output.flush();
    if (!output.good())
        return false;
    std::error_code permission_error;
    std::filesystem::permissions(path, std::filesystem::perms::owner_read |
        std::filesystem::perms::owner_write, std::filesystem::perm_options::replace, permission_error);
    if (permission_error)
        return false;
    result = candidate;
    return true;
#endif
}

void ReleaseHostRestoreLock(int& fd) noexcept
{
#ifndef _WIN32
    if (fd >= 0)
    {
        (void)::flock(fd, LOCK_UN);
        ::close(fd);
        fd = -1;
    }
#else
    (void)fd;
#endif
}

void PublishAuditMetric(
    observability::MetricStore& store,
    const std::string& host_scope_id,
    audit::AuditOperation operation,
    audit::AuditError error) noexcept
{
    using observability::MetricCategory;
    using observability::MetricEnvelope;
    using observability::MetricKind;
    using observability::MetricQuality;
    using observability::MetricRetentionClass;
    using observability::MetricScopeType;

    try
    {
        const auto timestamp = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        if (timestamp == 0)
            return;

        const auto publish = [&](const char* metric_id, MetricCategory category,
                                 MetricKind kind, double value, const char* unit,
                                 const char* provenance) {
            MetricEnvelope metric;
            metric.metric_id = metric_id;
            metric.category = category;
            metric.kind = kind;
            metric.value = value;
            metric.unit = unit;
            metric.source_id = "core.audit_log";
            metric.source_version = "1";
            metric.provenance_ref = provenance;
            metric.scope_type = MetricScopeType::Host;
            metric.scope_id = host_scope_id.empty() ? "local" : host_scope_id;
            metric.timestamp_unix_ms = timestamp;
            metric.confidence = 1.0;
            metric.quality = MetricQuality::Measured;
            metric.retention = MetricRetentionClass::Transient;
            static_cast<void>(store.Publish(std::move(metric)));
        };

        switch (operation)
        {
        case audit::AuditOperation::Open:
            if (error == audit::AuditError::Ok)
            {
                publish("audit.chain.integrity", MetricCategory::Health,
                    MetricKind::State, 1.0, "boolean", "core.audit_log.open");
            }
            else
            {
                if (error == audit::AuditError::IntegrityFailure)
                    publish("audit.chain.integrity", MetricCategory::Health,
                        MetricKind::State, 0.0, "boolean", "core.audit_log.open");
                publish("audit.open.errors", MetricCategory::Error,
                    MetricKind::Counter, 1.0, "count", "core.audit_log.open");
            }
            break;
        case audit::AuditOperation::Append:
            publish(error == audit::AuditError::Ok
                    ? "audit.append.successes" : "audit.append.failures",
                error == audit::AuditError::Ok ? MetricCategory::Audit : MetricCategory::Error,
                MetricKind::Counter, 1.0, "count", "core.audit_log.append");
            break;
        case audit::AuditOperation::VerifyChain:
            publish("audit.chain.integrity", MetricCategory::Health,
                MetricKind::State, error == audit::AuditError::Ok ? 1.0 : 0.0,
                "boolean", "core.audit_log.verify_chain");
            if (error != audit::AuditError::Ok)
                publish("audit.chain.errors", MetricCategory::Error,
                    MetricKind::Counter, 1.0, "count", "core.audit_log.verify_chain");
            break;
        }
    }
    catch (...)
    {
        // Metrics are best-effort and cannot change audit or host behavior.
    }
}
} // namespace

SovereignHost::SovereignHost(HostConfig config)
    : config_(std::move(config))
{
    if (const char* m = std::getenv("SOVEREIGN_OLLAMA_MODEL");
        m != nullptr && m[0] != '\0')
    {
        config_.default_model = m;
    }
    if (const char* o = std::getenv("OLLAMA_HOST");
        o != nullptr && o[0] != '\0')
    {
        config_.ollama_base = o;
    }
}

SovereignHost::~SovereignHost()
{
    Close();
}

bool SovereignHost::Open()
{
    if (open_)
    {
        return true;
    }
    std::string restore_recovery_detail;
    if (!archive::ArchiveService::RecoverInterruptedRestore(
            config_.data_root, restore_recovery_detail))
    {
        std::cerr << "[sovereign] restore recovery blocked host startup: "
                  << restore_recovery_detail << '\n';
        return false;
    }
    std::error_code ec;
    const auto data_parent = config_.data_root.parent_path();
    if (!data_parent.empty())
        std::filesystem::create_directories(data_parent, ec);
    if (ec || !AcquireHostRestoreLock(config_.data_root, restore_lock_fd_))
    {
        return false;
    }
    std::filesystem::create_directories(config_.data_root, ec);
    if (ec)
    {
        ReleaseHostRestoreLock(restore_lock_fd_);
        return false;
    }
    std::string peer_import_recovery_detail;
    if (!sync::PeerBundleService::RecoverInterruptedImport(
            config_.data_root, peer_import_recovery_detail))
    {
        std::cerr << "[sovereign] peer import recovery blocked host startup: "
                  << peer_import_recovery_detail << '\n';
        ReleaseHostRestoreLock(restore_lock_fd_);
        return false;
    }
    if (!LoadOrCreateCoreHostId(config_.data_root, core_host_id_))
    {
        ReleaseHostRestoreLock(restore_lock_fd_);
        return false;
    }

    const auto metrics = metrics_;
    const auto metrics_scope_id = core_host_id_;
    audit_.SetObserver([metrics, metrics_scope_id](
        audit::AuditOperation operation, audit::AuditError error) {
        PublishAuditMetric(*metrics, metrics_scope_id, operation, error);
    });

    // Mark the host as entering its open transaction so every later failure
    // can use the same complete rollback path.
    open_ = true;
    const auto fail_open = [this]() {
        Close();
        return false;
    };

    auto source_root = config_.source_root;
    if (source_root.empty())
    {
        if (const char* configured = std::getenv("SOVEREIGN_SOURCE_ROOT");
            configured != nullptr && configured[0] != '\0')
        {
            source_root = configured;
        }
        else
        {
            source_root = std::filesystem::current_path();
        }
    }
    std::error_code source_error;
    const bool valid_source_root =
        std::filesystem::exists(source_root / "CMakeLists.txt", source_error) &&
        std::filesystem::is_directory(source_root / "core", source_error);
    if (source_error || !valid_source_root)
    {
        source_root.clear();
    }

    if (nodes_.Open(config_.data_root) != node::NodeError::Ok)
    {
        return fail_open();
    }
    if (capabilities_.Open(config_.data_root) != capability::CapabilityError::Ok)
    {
        return fail_open();
    }
    (void)capabilities_.SeedDefaults();
    capability_gate_ = std::make_unique<capability::CapabilityGate>(capabilities_);

    purpose_.SetCapabilityGate(capability_gate_.get());
    purpose_.SetGovernanceService(&governance_);
    purpose_.SetAuditLog(&audit_);
    purpose_.LoadFromDirectory(config_.data_root / "purposes");
    if (!source_root.empty())
    {
        purpose_.LoadFromDirectory(source_root / "purposes");
    }

    if (semantic_.Open(config_.data_root / "semantic") != semantic::SemanticError::Ok)
    {
        return fail_open();
    }
    if (agent_.Open(config_.data_root / "agent") != agent::AgentError::Ok)
    {
        return fail_open();
    }
    if (goals_.Open(config_.data_root / "goals") != goals::GoalsError::Ok)
    {
        return fail_open();
    }
    if (policy_.Open(config_.data_root / "policy") != policy::PolicyError::Ok)
    {
        return fail_open();
    }
    if (audit_.Open(config_.data_root / "audit") != audit::AuditError::Ok)
    {
        return fail_open();
    }
    if (identity_store_.Open(config_.data_root / "identity") != identity::IdentityError::Ok)
    {
        return fail_open();
    }
    identity::IdentityConfig identity_config = identity::DefaultIdentityConfig();
    identity_config.data_directory = config_.data_root / "identity";
    if (config_.owner_face_verification_enabled)
    {
        if (config_.owner_face_template_key_file.empty() ||
            config_.owner_face_yunet_model.empty() ||
            config_.owner_face_sface_model.empty())
            return fail_open();

        face_template_key_provider_ =
            std::make_unique<identity::SystemdCredentialFaceTemplateKeyProvider>(
                config_.owner_face_template_key_file);
        face_template_store_ = std::make_unique<identity::OwnerFaceTemplateStore>(
            config_.data_root / "identity" / "owner-face-templates",
            *face_template_key_provider_);
        face_matcher_ = std::make_unique<identity::OpenCvOwnerFaceMatcher>(
            config_.owner_face_yunet_model, config_.owner_face_sface_model);
        identity::OwnerFaceVerificationConfig face_config;
        face_config.minimum_cosine_similarity =
            config_.owner_face_minimum_cosine_similarity;
        face_config.similarity_threshold_qualified =
            config_.owner_face_similarity_threshold_qualified;
        face_verification_provider_ =
            std::make_unique<identity::LocalOwnerFaceVerificationProvider>(
                *face_template_store_, *face_matcher_, face_config);
        if (face_verification_provider_->Open() != identity::IdentityError::Ok)
            return fail_open();

        audit::AuditEntry face_provider_entry;
        face_provider_entry.category = "identity";
        face_provider_entry.action = "owner_face_provider_ready";
        face_provider_entry.detail =
            std::string("model=opencv-zoo-sface-2021dec;threshold_qualified=") +
            (config_.owner_face_similarity_threshold_qualified ? "1" : "0");
        if (!audit_.Append(face_provider_entry).Ok())
            return fail_open();
    }
    if (config_.owner_trusted_device_verification_enabled)
    {
        trusted_device_store_ = std::make_unique<identity::OwnerTrustedDeviceStore>(
            config_.data_root / "identity" / "trusted-devices");
        trusted_device_verification_provider_ =
            std::make_unique<identity::LocalOwnerTrustedDeviceVerificationProvider>(
                *trusted_device_store_);
        if (trusted_device_verification_provider_->Open() != identity::IdentityError::Ok)
            return fail_open();

        audit::AuditEntry trusted_device_provider_entry;
        trusted_device_provider_entry.category = "identity";
        trusted_device_provider_entry.action = "owner_trusted_device_provider_ready";
        trusted_device_provider_entry.detail = "method=ed25519-device-possession-v1;private_key_storage=device_owned";
        if (!audit_.Append(trusted_device_provider_entry).Ok())
            return fail_open();
    }

    identity_ = std::make_unique<identity::IdentityService>(
        identity_store_, identity_config, nullptr, nullptr,
        face_verification_provider_.get(),
        trusted_device_verification_provider_.get(), &audit_);

    if (governance_.Open(config_.data_root / "governance") != governance::GovernanceError::Ok)
    {
        return fail_open();
    }

    adapter_trust_store_ = std::make_shared<adapter_registry::SqliteAdapterTrustStore>(
        (config_.data_root / "adapters" / "trust.sqlite").string());
    if (!adapter_trust_store_->Ready() || !adapter_trust_store_->Durable())
        return fail_open();
    adapter_trust_manager_ = std::make_unique<adapter_registry::AdapterTrustManager>(
        governance_, *capability_gate_, *adapter_trust_store_, audit_);
    adapter_discovery_ = std::make_unique<adapter_registry::AdapterDiscoveryService>(
        adapter_provider_catalog_, *adapter_trust_store_, metrics_, core_host_id_);
    adapter_dispatch_ = std::make_unique<AdapterDispatchCoordinator>(
        adapter_provider_catalog_, *adapter_discovery_, *adapter_trust_store_,
        governance_, audit_);
    execution_reconciliation_ = std::make_unique<ExecutionReconciliationService>(
        governance_, audit_);
    if (memory_.Open(config_.data_root / "memory") != memory::MemoryError::Ok)
    {
        return fail_open();
    }
    if (workspace_.Open(config_.data_root / "workspace") != workspace::WorkspaceError::Ok)
    {
        return fail_open();
    }
    if (archive_.Open(config_.data_root / "archive") != archive::ArchiveError::Ok)
    {
        return fail_open();
    }
    if (sync_.Open(config_.data_root / "sync") != sync::SyncError::Ok)
    {
        return fail_open();
    }

    models_ = std::make_unique<model_router::ModelRouter>(
        config_.ollama_base, metrics_, core_host_id_);
    curiosity_ = std::make_unique<cognitive::CuriosityEngine>(&memory_);

    evolution_ = std::make_unique<cognitive::EvolutionEngine>(source_root, &memory_);
    sandbox_evolution_ = std::make_unique<cognitive::SandboxedEvolutionEngine>(
        source_root,
        config_.data_root / "sandbox");
    desktop_ = std::make_unique<DesktopOperatorGateway>(*this);
    external_ = std::make_unique<ExternalInterfaceGateway>(*this);
    api_gateway_ = std::make_unique<ApiGatewayService>(*this);
    cognitive_ = std::make_unique<cognitive::CognitiveService>(
        governance_, &memory_, models_.get(), config_.default_model);
    executor_ = std::make_unique<executor::ActionExecutor>(
        *cognitive_, &policy_, metrics_, core_host_id_);
    briefing_ = std::make_unique<briefing::BriefingService>(
        goals_, governance_, memory_, workspace_, audit_);
    peer_ = std::make_unique<sync::PeerBundleService>(
        goals_, memory_, semantic_, audit_, sync_, config_.data_root);

    return true;
}

bool SovereignHost::ConfigureWorkspaceRuntimeTrustStore(
    std::shared_ptr<workspace_runtime::ProviderTrustRegistry> trust_store,
    workspace_runtime::ReceiptVerificationPolicy verification_policy)
{
    if (!open_ || runtime_trust_manager_ || !trust_store || !capability_gate_)
        return false;
    const auto audit_chain = audit_.VerifyChain();
    if (!audit_chain.Ok() || !audit_chain.value)
        return false;
    if (!trust_store->Durable() && !verification_policy.allow_ephemeral_trust_store)
        return false;
    runtime_trust_store_ = std::move(trust_store);
    runtime_trust_manager_ = std::make_unique<workspace_runtime::WorkspaceRuntimeTrustManager>(
        governance_, *capability_gate_, *runtime_trust_store_, audit_);
    return true;
}

bool SovereignHost::RegisterAdapterProvider(std::shared_ptr<adapters::AdapterProvider> provider)
{
    return open_ && adapter_discovery_ && adapter_provider_catalog_.Register(std::move(provider));
}

bool SovereignHost::UnregisterAdapterProvider(const std::string& adapter_id)
{
    return open_ && adapter_provider_catalog_.Unregister(adapter_id);
}

std::vector<adapter_registry::AdapterDiscoveryCandidate> SovereignHost::DiscoverAdapters(
    const adapter_registry::AdapterDiscoveryQuery& query,
    std::uint64_t now_unix_seconds,
    bool allow_test_only) const
{
    if (!open_ || !adapter_discovery_)
        return {};
    return adapter_discovery_->Discover(query, now_unix_seconds, allow_test_only);
}

std::expected<std::shared_ptr<adapters::AdapterProvider>, adapters::AdapterError>
SovereignHost::SelectAdapter(
    const adapter_registry::AdapterDiscoveryQuery& query,
    std::uint64_t now_unix_seconds,
    bool allow_test_only) const
{
    if (!open_ || !adapter_discovery_)
        return std::unexpected(adapters::AdapterError{
            adapters::AdapterErrorCode::Unavailable,
            adapters::AdapterDispatchState::NotDispatched,
            false,
            "Core adapter discovery is not open"});
    return adapter_discovery_->SelectUnique(query, now_unix_seconds, allow_test_only);
}

ExecutionReconciliationPreparation SovereignHost::PrepareExecutionReconciliation(
    const cognitive::ExecutionLedgerKey& key,
    std::size_t step_index,
    const cognitive::ExecutionReplayLedger& ledger,
    const ExecutionReconciliationEvidenceInspector& inspector) const
{
    if (!open_ || !execution_reconciliation_)
        return {ExecutionReconciliationError::LedgerUnavailable, {}, {}};
    return execution_reconciliation_->Prepare(key, step_index, ledger, inspector);
}

ExecutionReconciliationError SovereignHost::ReconcileExecution(
    const sovereign::PrincipalId& owner,
    const governance::DecisionId& owner_decision,
    const cognitive::ExecutionLedgerKey& key,
    std::size_t step_index,
    cognitive::ExecutionReplayLedger& ledger,
    const ExecutionReconciliationEvidenceInspector& inspector) const
{
    if (!open_ || !execution_reconciliation_)
        return ExecutionReconciliationError::LedgerUnavailable;
    return execution_reconciliation_->Reconcile(
        owner, owner_decision, key, step_index, ledger, inspector);
}

cognitive::StepExecutionReceipt SovereignHost::DispatchAdapterStep(
    const cognitive::ExecutionSequence& sequence,
    const governance::DecisionId& owner_decision,
    const cognitive::OrchestrationStep& step,
    const cognitive::CapabilityAuthorizationProvider& authorization,
    cognitive::ExecutionReplayLedger& replay_ledger) const
{
    if (!open_ || !adapter_dispatch_)
        return {false, "Core adapter dispatch is not open", {},
            cognitive::StepDispatchState::NotDispatched};
    return adapter_dispatch_->Dispatch(
        sequence, owner_decision, step, authorization, replay_ledger);
}

cognitive::StepExecutor SovereignHost::CreateAdapterStepExecutor(
    cognitive::ExecutionSequence sequence,
    governance::DecisionId owner_decision,
    const cognitive::CapabilityAuthorizationProvider& authorization,
    cognitive::ExecutionReplayLedger& replay_ledger) const
{
    return [this, sequence = std::move(sequence), owner_decision,
            &authorization, &replay_ledger](const cognitive::OrchestrationStep& step) {
        return DispatchAdapterStep(
            sequence, owner_decision, step, authorization, replay_ledger);
    };
}

governance::Result<governance::DecisionId> SovereignHost::RequestWorkspaceRuntimeProviderActivation(
    const ::sovereign::PrincipalId& requester,
    governance::GovernanceRole requester_role,
    const std::string& provider_id,
    const std::string& key_id,
    const std::string& catalog_digest,
    const std::string& summary)
{
    governance::Result<governance::DecisionId> result;
    constexpr auto action = "workspace.runtime.provider.activate";
    if (!open_ || runtime_coordinator_ || pending_runtime_activation_ ||
        !runtime_trust_store_ || !runtime_trust_store_->Durable() ||
        ::sovereign::IsNil(requester) ||
        !governance::AtLeast(requester_role, governance::GovernanceRole::Operator) ||
        summary.empty() || summary.size() > 512)
    {
        result.error = governance::GovernanceError::InvalidArgument;
        return result;
    }

    const auto audit_chain = audit_.VerifyChain();
    if (!audit_chain.Ok() || !audit_chain.value)
    {
        result.error = governance::GovernanceError::StorageFailure;
        return result;
    }

    workspace_runtime::ProviderPublicKey enrolled_key;
    if (!runtime_trust_store_->Resolve(provider_id, key_id, enrolled_key) ||
        enrolled_key.provider_id != provider_id || enrolled_key.key_id != key_id)
    {
        result.error = governance::GovernanceError::NotFound;
        return result;
    }
    workspace_runtime::ProviderDescriptor pinned_descriptor;
    std::string descriptor_digest;
    if (!runtime_trust_store_->ResolveDescriptor(provider_id, pinned_descriptor, descriptor_digest) ||
        descriptor_digest.empty() ||
        descriptor_digest != workspace_runtime::ProviderDescriptorDigest(pinned_descriptor))
    {
        result.error = governance::GovernanceError::NotFound;
        return result;
    }

    const auto evidence = workspace_runtime::ProviderActivationEvidenceRef(
        provider_id, key_id, descriptor_digest, catalog_digest);
    if (evidence.empty())
    {
        result.error = governance::GovernanceError::InvalidArgument;
        return result;
    }
    const auto rule = governance_.RuleFor(action);
    if (rule.action != action || rule.allow_auto_approval ||
        rule.minimum_approval_authority_role != governance::GovernanceRole::Owner)
    {
        result.error = governance::GovernanceError::Unauthorized;
        return result;
    }

    const auto requested = governance_.RequestDecision(
        requester, requester_role, action, summary, evidence);
    if (!requested.Ok())
    {
        result.error = requested.error;
        return result;
    }

    audit::AuditEntry entry;
    entry.category = "workspace_runtime_provider";
    entry.action = "activation_requested";
    entry.actor = requester;
    entry.subject = provider_id + "/" + key_id;
    entry.detail = "decision=" + ::sovereign::ToHex(requested.value.bytes) +
        ";descriptor=" + descriptor_digest + ";catalog=" + catalog_digest;
    if (!audit_.Append(entry).Ok())
    {
        result.error = governance::GovernanceError::StorageFailure;
        return result;
    }
    result.value = requested.value;
    return result;
}

workspace_runtime::RuntimeProviderError SovereignHost::AuthorizeWorkspaceRuntimeProviderActivation(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& key_id,
    const std::string& descriptor_digest,
    const std::string& catalog_digest,
    std::uint64_t now_unix)
{
    using namespace workspace_runtime;
    if (!open_ || runtime_coordinator_ || !runtime_trust_store_ || !runtime_trust_manager_ ||
        !runtime_trust_store_->Durable() || now_unix == 0 ||
        now_unix > std::numeric_limits<std::uint64_t>::max() - 60)
        return RuntimeProviderError::Unavailable;

    workspace_runtime::ProviderPublicKey enrolled_key;
    if (!runtime_trust_store_->Resolve(provider_id, key_id, enrolled_key))
        return RuntimeProviderError::UnknownProviderKey;
    workspace_runtime::ProviderDescriptor pinned_descriptor;
    std::string pinned_digest;
    if (!runtime_trust_store_->ResolveDescriptor(provider_id, pinned_descriptor, pinned_digest) ||
        pinned_digest != descriptor_digest ||
        pinned_digest != ProviderDescriptorDigest(pinned_descriptor))
        return RuntimeProviderError::ProviderDescriptorMismatch;

    const auto authorized = runtime_trust_manager_->AuthorizeActivation(
        actor, owner_decision, provider_id, key_id, descriptor_digest, catalog_digest, now_unix);
    if (authorized != RuntimeProviderError::Ok)
        return authorized;

    pending_runtime_activation_ = PendingRuntimeActivation{
        provider_id, key_id, descriptor_digest, catalog_digest, now_unix + 60};
    return RuntimeProviderError::Ok;
}

workspace_runtime::RuntimeProviderError SovereignHost::AbortWorkspaceRuntimeProviderActivation(
    const ::sovereign::SessionId& owner_session,
    const std::string& reason)
{
    if (!open_ || !identity_ || reason.empty() || reason.size() > 256 ||
        reason.find('\0') != std::string::npos)
        return workspace_runtime::RuntimeProviderError::Unavailable;
    const auto session = identity_->ValidateSession(owner_session);
    if (!session.Ok())
        return workspace_runtime::RuntimeProviderError::GovernanceDenied;
    const auto principal = identity_->GetPrincipal(session.value.principal_id);
    if (!principal.Ok() || principal.value.kind != identity::PrincipalKind::Owner ||
        principal.value.status != identity::PrincipalStatus::Active)
        return workspace_runtime::RuntimeProviderError::GovernanceDenied;

    const std::string provider_id = pending_runtime_activation_ ?
        pending_runtime_activation_->provider_id : "sovereign.hybrid.workspace-runtime";
    pending_runtime_activation_.reset();
    audit::AuditEntry entry;
    entry.category = "workspace_runtime_provider";
    entry.action = "activation_failed";
    entry.actor = principal.value.id;
    entry.subject = provider_id;
    entry.detail = "owner-authorized activation rolled back: " + reason;
    return audit_.Append(entry).Ok() ?
        workspace_runtime::RuntimeProviderError::Ok :
        workspace_runtime::RuntimeProviderError::AuditUnavailable;
}

bool SovereignHost::ConfigureWorkspaceRuntime(
    std::shared_ptr<workspace_runtime::WorkspaceRuntimeProvider> provider,
    std::shared_ptr<workspace_runtime::ProviderReceiptReplayGuard> replay_guard,
    std::uint64_t now_unix,
    std::uint64_t session_ttl_seconds,
    workspace_runtime::ReceiptVerificationPolicy verification_policy)
{
    if (!open_ || runtime_coordinator_ || !runtime_trust_store_ || !runtime_trust_manager_ ||
        !provider || !replay_guard || !capability_gate_)
        return false;
    const auto audit_chain = audit_.VerifyChain();
    if (!audit_chain.Ok() || !audit_chain.value)
        return false;
    if (!runtime_trust_store_->Durable() && !verification_policy.allow_ephemeral_trust_store)
        return false;
    if (!replay_guard->Durable() && !verification_policy.allow_ephemeral_replay_guard)
        return false;

    workspace_runtime::ProviderDescriptor advertised_descriptor;
    try
    {
        advertised_descriptor = provider->InspectProvider();
    }
    catch (...)
    {
        return false;
    }
    if (!pending_runtime_activation_ ||
        now_unix > pending_runtime_activation_->expires_at_unix ||
        advertised_descriptor.provider_id != pending_runtime_activation_->provider_id ||
        workspace_runtime::ProviderDescriptorDigest(advertised_descriptor) != pending_runtime_activation_->descriptor_digest ||
        provider->ActivationSigningKeyId() != pending_runtime_activation_->key_id ||
        provider->ActivationCatalogDigest() != pending_runtime_activation_->catalog_digest)
    {
        pending_runtime_activation_.reset();
        return false;
    }

    workspace_runtime::ProviderDescriptor trusted_descriptor;
    std::string trusted_descriptor_digest;
    if (!runtime_trust_store_->ResolveDescriptor(advertised_descriptor.provider_id,
            trusted_descriptor, trusted_descriptor_digest) ||
        trusted_descriptor_digest != workspace_runtime::ProviderDescriptorDigest(trusted_descriptor))
        return false;

    workspace_runtime::ProviderSessionAuthority session_authority(audit_);
    auto session_result = session_authority.Establish(*provider, trusted_descriptor, core_host_id_,
        *runtime_trust_store_, now_unix, session_ttl_seconds, verification_policy);
    if (!session_result.Ok() ||
        session_result.session.signing_key_id != pending_runtime_activation_->key_id)
    {
        pending_runtime_activation_.reset();
        return false;
    }

    runtime_session_id_ = session_result.session.session_id;
    runtime_provider_ = std::move(provider);
    runtime_replay_guard_ = std::move(replay_guard);
    runtime_coordinator_ = std::make_unique<workspace_runtime::WorkspaceRuntimeCoordinator>(
        governance_, *capability_gate_, *runtime_provider_, std::move(trusted_descriptor),
        std::move(session_result.session), *runtime_trust_store_, *runtime_replay_guard_, audit_,
        verification_policy);
    pending_runtime_activation_.reset();

    audit::AuditEntry activation_entry;
    activation_entry.category = "workspace_runtime_provider";
    activation_entry.action = "activation_succeeded";
    activation_entry.subject = runtime_provider_->InspectProvider().provider_id;
    activation_entry.detail = "owner-approved activation completed; session=" + runtime_session_id_;
    if (!audit_.Append(activation_entry).Ok())
    {
        execution_reconciliation_.reset();
    runtime_coordinator_.reset();
        runtime_provider_.reset();
        runtime_replay_guard_.reset();
        runtime_session_id_.clear();
        return false;
    }
    return true;
}

workspace_runtime::RuntimeProviderError SovereignHost::PinWorkspaceRuntimeProviderDescriptor(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const workspace_runtime::ProviderDescriptor& descriptor,
    std::uint64_t now_unix)
{
    if (!runtime_trust_manager_)
        return workspace_runtime::RuntimeProviderError::Unavailable;
    return runtime_trust_manager_->PinDescriptor(actor, owner_decision, descriptor, now_unix);
}

workspace_runtime::RuntimeProviderError SovereignHost::ReplaceWorkspaceRuntimeProviderDescriptor(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& expected_current_digest,
    const workspace_runtime::ProviderDescriptor& replacement,
    std::uint64_t now_unix)
{
    if (!runtime_trust_manager_)
        return workspace_runtime::RuntimeProviderError::Unavailable;
    return runtime_trust_manager_->ReplaceDescriptor(
        actor, owner_decision, provider_id, expected_current_digest, replacement, now_unix);
}

workspace_runtime::RuntimeProviderError SovereignHost::RevokeWorkspaceRuntimeProviderDescriptor(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& expected_current_digest,
    std::uint64_t now_unix)
{
    if (!runtime_trust_manager_)
        return workspace_runtime::RuntimeProviderError::Unavailable;
    return runtime_trust_manager_->RevokeDescriptor(
        actor, owner_decision, provider_id, expected_current_digest, now_unix);
}

workspace_runtime::RuntimeProviderError SovereignHost::RevokeWorkspaceRuntimeSession(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& session_id,
    std::uint64_t now_unix)
{
    if (!runtime_trust_manager_)
        return workspace_runtime::RuntimeProviderError::Unavailable;
    return runtime_trust_manager_->RevokeSession(
        actor, owner_decision, provider_id, session_id, now_unix);
}

workspace_runtime::RuntimeProviderError SovereignHost::TrustWorkspaceRuntimeProviderKey(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const workspace_runtime::ProviderPublicKey& key,
    std::uint64_t now_unix)
{
    if (!runtime_trust_manager_)
        return workspace_runtime::RuntimeProviderError::Unavailable;
    return runtime_trust_manager_->TrustKey(actor, owner_decision, key, now_unix);
}

workspace_runtime::RuntimeProviderError SovereignHost::RotateWorkspaceRuntimeProviderKey(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& old_key_id,
    const workspace_runtime::ProviderPublicKey& replacement,
    std::uint64_t now_unix)
{
    if (!runtime_trust_manager_)
        return workspace_runtime::RuntimeProviderError::Unavailable;
    return runtime_trust_manager_->RotateKey(
        actor, owner_decision, provider_id, old_key_id, replacement, now_unix);
}

workspace_runtime::RuntimeProviderError SovereignHost::RevokeWorkspaceRuntimeProviderKey(
    const ::sovereign::PrincipalId& actor,
    const governance::DecisionId& owner_decision,
    const std::string& provider_id,
    const std::string& key_id,
    std::uint64_t now_unix)
{
    if (!runtime_trust_manager_)
        return workspace_runtime::RuntimeProviderError::Unavailable;
    return runtime_trust_manager_->RevokeKey(actor, owner_decision, provider_id, key_id, now_unix);
}

WorkspaceRuntimeDispatchPreparation SovereignHost::PrepareWorkspaceRuntimeExecute(
    const ::sovereign::PrincipalId& actor,
    const std::string& workspace_slug,
    const std::string& task_id,
    const std::string& working_directory_relative,
    const std::vector<std::string>& arguments,
    std::uint32_t timeout_ms,
    std::uint64_t now_unix_seconds)
{
    WorkspaceRuntimeDispatchPreparation result;
    if (!open_ || !runtime_provider_ || !runtime_coordinator_ ||
        workspace_slug.empty() || task_id.empty() || actor.bytes == std::array<std::uint8_t, 16>{})
    {
        result.error = workspace_runtime::RuntimeProviderError::Unavailable;
        return result;
    }

    const auto* manifest = workspace::FindExecutionManifest(workspace_slug);
    if (manifest == nullptr || manifest->runtime_maturity == workspace::WorkspaceRuntimeMaturity::ContractOnly ||
        !manifest->runtime_provisioning_enabled || !manifest->image_digest_pinned ||
        !manifest->package_versions_pinned || !manifest->workspace_data_mount_required ||
        (manifest->storage_policy == workspace::WorkspaceStoragePolicy::SensitivePrivatePersistent &&
            !manifest->at_rest_encryption_required) ||
        manifest->package_manifest_state == "names_only_unpinned" ||
        manifest->network_egress_enabled ||
        (manifest->substrate != "container" && manifest->substrate != "sandbox"))
    {
        result.error = workspace_runtime::RuntimeProviderError::UnsupportedOperation;
        return result;
    }

    const auto workspace_list = workspace_.List();
    if (!workspace_list.Ok())
    {
        result.error = workspace_runtime::RuntimeProviderError::Unavailable;
        return result;
    }
    const auto workspace_record = std::find_if(
        workspace_list.value.begin(), workspace_list.value.end(),
        [&workspace_slug](const workspace::Workspace& item) {
            return item.kind == workspace_slug && item.status == workspace::WorkspaceStatus::Active;
        });
    if (workspace_record == workspace_list.value.end())
    {
        result.error = workspace_runtime::RuntimeProviderError::InvalidRequest;
        return result;
    }

    const auto* profile = workspace::FindResourceProfile(manifest->resource_profile_id);
    if (profile == nullptr)
    {
        result.error = workspace_runtime::RuntimeProviderError::ProviderDescriptorMismatch;
        return result;
    }

    workspace_runtime::WorkspaceRuntimeBackendInfo backend;
    const auto backend_status = runtime_provider_->DescribeWorkspaceBackend(
        workspace_slug, manifest->substrate, backend);
    if (backend_status != workspace_runtime::RuntimeProviderError::Ok)
    {
        result.error = backend_status;
        return result;
    }
    const auto expected_storage_gib =
        (static_cast<std::uint64_t>(profile->persistent_storage_limit_mb) + 1023U) / 1024U;
    if (backend.cpu_limit != profile->cpu_limit ||
        backend.memory_limit_mb != profile->memory_limit_mb ||
        backend.process_limit != profile->process_limit ||
        backend.storage_limit_gib != expected_storage_gib ||
        backend.image_digest.empty() || backend.resource_policy_digest.empty() ||
        backend.isolation_policy_digest.empty())
    {
        result.error = workspace_runtime::RuntimeProviderError::ProviderDescriptorMismatch;
        return result;
    }

    workspace_runtime::ExecuteRequest execute;
    execute.task_id = task_id;
    execute.capability_id = "workspace.runtime.execute";
    execute.working_directory_relative = working_directory_relative;
    execute.arguments = arguments;
    execute.timeout_ms = timeout_ms;
    execute.task_digest = workspace_runtime::ComputeRuntimeExecutionTaskDigest(
        execute.task_id, execute.capability_id, execute.working_directory_relative,
        execute.arguments, execute.timeout_ms);
    result.payload = execute;

    auto& context = result.context;
    context.request_id = RandomHex(16);
    context.idempotency_key = RandomHex(16);
    context.core_nonce = RandomHex(32);
    if (context.request_id.empty() || context.idempotency_key.empty() || context.core_nonce.empty())
    {
        result.error = workspace_runtime::RuntimeProviderError::Unavailable;
        return result;
    }
    context.core_host_id = core_host_id_;
    context.workspace_id_hex = HexBytes(
        workspace_record->id.bytes.data(), workspace_record->id.bytes.size());
    context.workspace_slug = workspace_slug;
    context.substrate = manifest->substrate;
    context.runtime_instance_id =
        workspace_runtime::HybridRuntimeSupervisor::ComputeRuntimeInstanceId(workspace_slug, 1);
    context.instance_generation = 1;
    context.image_digest = backend.image_digest;
    context.profile_digest = workspace::ComputeWorkspaceResourceProfileDigest(*profile);
    context.policy_digest = workspace::ComputeWorkspaceExecutionPolicyDigest(*manifest);
    context.resource_policy_digest = backend.resource_policy_digest;
    context.isolation_policy_digest = backend.isolation_policy_digest;
    context.issued_at_unix = now_unix_seconds;
    // Give the Owner a practical review window while keeping the prepared
    // request short-lived; the coordinator revalidates expiry at dispatch.
    context.expires_at_unix = now_unix_seconds + 300;
    context.request_payload_digest = workspace_runtime::ComputeRuntimeRequestPayloadDigest(result.payload);

    if (context.profile_digest.empty() || context.policy_digest.empty() ||
        context.request_payload_digest.empty())
    {
        result.error = workspace_runtime::RuntimeProviderError::ProviderDescriptorMismatch;
        return result;
    }

    workspace_runtime::RuntimeOperationRequest request;
    request.context = context;
    request.payload = result.payload;
    result.error = workspace_runtime::ValidateRuntimeRequest(request);
    if (result.error != workspace_runtime::RuntimeProviderError::Ok)
        return result;

    result.authorization_evidence_ref =
        workspace_runtime::RuntimeAuthorizationEvidenceRef(context, result.payload);
    if (result.authorization_evidence_ref.empty())
    {
        result.error = workspace_runtime::RuntimeProviderError::InvalidRequest;
        return result;
    }

    const auto recommendation = Cognitive().RecommendAction(
        actor, "workspace.runtime.execute",
        "Execute task " + task_id + " in workspace " + workspace_slug,
        result.authorization_evidence_ref);
    if (!recommendation.Ok())
    {
        result.error = workspace_runtime::RuntimeProviderError::GovernanceDenied;
        return result;
    }
    result.decision_id.bytes = recommendation.value.governance_decision_id;
    result.error = workspace_runtime::RuntimeProviderError::Ok;
    return result;
}

workspace_runtime::RuntimeDispatchResult SovereignHost::DispatchWorkspaceRuntime(
    const ::sovereign::PrincipalId& actor,
    std::optional<governance::DecisionId> owner_decision,
    workspace_runtime::ProviderRequestContext context,
    workspace_runtime::RuntimeRequestPayload payload,
    std::uint64_t now_unix)
{
    if (!runtime_coordinator_)
        return {workspace_runtime::RuntimeProviderError::Unavailable, {}, {}};
    return runtime_coordinator_->Dispatch(
        actor, std::move(owner_decision), std::move(context), std::move(payload), now_unix);
}

void SovereignHost::Close() noexcept
{
    if (!open_)
    {
        ReleaseHostRestoreLock(restore_lock_fd_);
        return;
    }

    // A provider session belongs to this daemon lifetime. Revoke its durable
    // lease before dropping the trust store so a graceful shutdown cannot leave
    // an apparently active session behind for a later process.
    if (!runtime_session_id_.empty() && runtime_trust_store_)
    {
        try
        {
            workspace_runtime::ProviderSessionRecord session_record;
            const auto now_unix = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
            const bool resolved = runtime_trust_store_->ResolveSession(
                runtime_session_id_, session_record);
            const bool already_revoked = resolved && session_record.revoked_at_unix != 0;
            const bool revoked = already_revoked ||
                (resolved && now_unix != 0 && runtime_trust_store_->RevokeSession(
                    session_record.provider_id, runtime_session_id_, now_unix));
            audit::AuditEntry shutdown_entry;
            shutdown_entry.category = "workspace_runtime_provider";
            shutdown_entry.action = already_revoked
                ? "session_shutdown_already_revoked"
                : revoked ? "session_shutdown_revoked" : "session_shutdown_revoke_failed";
            shutdown_entry.subject = resolved ? session_record.provider_id : "active-provider-session";
            shutdown_entry.detail = "session=" + runtime_session_id_ +
                (revoked ? ";reason=core_shutdown" : ";reason=core_shutdown_revoke_failed");
            static_cast<void>(audit_.Append(shutdown_entry));
        }
        catch (...)
        {
            // Close is noexcept. The persisted lease remains bounded by its
            // signed expiry even if shutdown-time revocation cannot be recorded.
        }
    }

    // Drop runtime dispatch before releasing the provider, trust, replay, and
    // Core services it references.
    runtime_coordinator_.reset();
    pending_runtime_activation_.reset();
    runtime_session_id_.clear();
    runtime_trust_manager_.reset();
    runtime_provider_.reset();
    adapter_dispatch_.reset();
    adapter_discovery_.reset();
    adapter_trust_manager_.reset();
    adapter_trust_store_.reset();
    adapter_provider_catalog_.Clear();
    runtime_trust_store_.reset();
    runtime_replay_guard_.reset();
    core_host_id_.clear();

    // Drop adapters before closing the stores and services they reference.
    peer_.reset();
    briefing_.reset();
    executor_.reset();
    cognitive_.reset();
    api_gateway_.reset();
    external_.reset();
    desktop_.reset();
    sandbox_evolution_.reset();
    evolution_.reset();
    curiosity_.reset();
    models_.reset();
    identity_.reset();
    trusted_device_verification_provider_.reset();
    trusted_device_store_.reset();
    face_verification_provider_.reset();
    face_matcher_.reset();
    face_template_store_.reset();
    face_template_key_provider_.reset();

    purpose_.SetCapabilityGate(nullptr);
    purpose_.SetGovernanceService(nullptr);
    purpose_.SetAuditLog(nullptr);
    capability_gate_.reset();

    sync_.Close();
    archive_.Close();
    workspace_.Close();
    memory_.Close();
    governance_.Close();
    identity_store_.Close();
    policy_.Close();
    goals_.Close();
    agent_.Close();
    semantic_.Close();
    audit_.SetObserver({});
    audit_.Close();
    capabilities_.Close();
    nodes_.Close();
    if (metrics_)
        static_cast<void>(metrics_->ClearTransient());
    ReleaseHostRestoreLock(restore_lock_fd_);
    open_ = false;
}

} // namespace sovereign::product
