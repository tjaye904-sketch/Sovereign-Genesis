#include "sovereign_host.hpp"
#include "test_require.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace sovereign::product;
int main()
{
    const auto root = std::filesystem::temp_directory_path() / "sov_host_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    HostConfig cfg;
    cfg.data_root = root;
    SovereignHost host(cfg);
    REQUIRE(host.Open());
    bool audit_chain_healthy = false;
    for (const auto& metric : host.Metrics().Snapshot())
    {
        if (metric.metric_id == "audit.chain.integrity")
        {
            audit_chain_healthy = metric.category == sovereign::observability::MetricCategory::Health &&
                metric.kind == sovereign::observability::MetricKind::State && metric.value == 1.0;
            REQUIRE(metric.workspace_id.empty());
            REQUIRE(metric.session_id.empty());
            REQUIRE(metric.source_id == "core.audit_log");
        }
    }
    REQUIRE(audit_chain_healthy);
    REQUIRE(!host.OwnerFaceVerificationReady());
    REQUIRE(!host.OwnerTrustedDeviceVerificationReady());
    REQUIRE(host.Identity().BootstrapOwner("owner", "secret-pass").Ok());
    REQUIRE(host.Identity().Authenticate("owner", "secret-pass").Ok());
    REQUIRE(host.Workspace().Create("main", "development").Ok());
    sovereign::audit::AuditEntry audit_probe;
    audit_probe.category = "test";
    audit_probe.action = "observer_probe";
    audit_probe.subject = "fixture";
    audit_probe.detail = "non-sensitive test fixture";
    REQUIRE(host.Audit().Append(audit_probe).Ok());
    sovereign::audit::AuditEntry invalid_audit_probe;
    invalid_audit_probe.action = "invalid_observer_probe";
    REQUIRE(host.Audit().Append(invalid_audit_probe).error == sovereign::audit::AuditError::InvalidArgument);
    bool audit_append_counted = false;
    bool audit_append_failure_counted = false;
    for (const auto& metric : host.Metrics().Snapshot())
    {
        if (metric.metric_id == "audit.append.successes")
        {
            audit_append_counted = metric.category == sovereign::observability::MetricCategory::Audit &&
                metric.kind == sovereign::observability::MetricKind::Counter && metric.value >= 1.0;
            REQUIRE(metric.workspace_id.empty());
            REQUIRE(metric.session_id.empty());
            REQUIRE(metric.scope_id == host.CoreHostId());
            REQUIRE(metric.provenance_ref == "core.audit_log.append");
        }
        if (metric.metric_id == "audit.append.failures")
        {
            audit_append_failure_counted = metric.category == sovereign::observability::MetricCategory::Error &&
                metric.kind == sovereign::observability::MetricKind::Counter && metric.value >= 1.0;
            REQUIRE(metric.workspace_id.empty());
            REQUIRE(metric.session_id.empty());
            REQUIRE(metric.scope_id == host.CoreHostId());
        }
    }
    REQUIRE(audit_append_counted);
    REQUIRE(audit_append_failure_counted);
    host.Close();
    REQUIRE(host.Metrics().Size() == 0);
    SovereignHost host2(cfg);
    REQUIRE(host2.Open());
    REQUIRE(host2.Workspace().List().value.size() == 1);
    host2.Close();

    // Startup must recover an interrupted directory swap before creating or
    // opening any data-root stores.
    const auto recovery_parent = std::filesystem::temp_directory_path() / "sov_host_restore_recovery";
    std::filesystem::remove_all(recovery_parent, ec);
    std::filesystem::create_directories(recovery_parent, ec);
    REQUIRE(!ec);
    const auto recovery_root = recovery_parent / "data-root";
    const auto recovery_stage = recovery_parent / "data-root.restore-fixture";
    const auto recovery_backup = recovery_parent / "data-root.backup-fixture";
    std::filesystem::create_directories(recovery_backup, ec);
    REQUIRE(!ec);
    { std::ofstream old_state(recovery_backup / "old-state.txt"); old_state << "restored-before-open"; }
    std::filesystem::create_directories(recovery_stage, ec);
    REQUIRE(!ec);
    { std::ofstream uncommitted(recovery_stage / "uncommitted.txt"); uncommitted << "discard"; }
    const auto recovery_journal = recovery_parent / ".data-root.sovereign-restore.journal";
    {
        std::ofstream journal(recovery_journal);
        journal << "SOVEREIGN_RESTORE_TXN_V1\n"
                << "stage=" << recovery_stage.filename().string() << "\n"
                << "backup=" << recovery_backup.filename().string() << "\n"
                << "had_target=1\nphase=old_moved\n";
        REQUIRE(journal.good());
    }
    HostConfig recovery_cfg;
    recovery_cfg.data_root = recovery_root;
    SovereignHost recovery_host(recovery_cfg);
    REQUIRE(recovery_host.Open());
    {
        std::ifstream old_state(recovery_root / "old-state.txt");
        std::string value;
        std::getline(old_state, value);
        REQUIRE(value == "restored-before-open");
    }
    REQUIRE(!std::filesystem::exists(recovery_root / "uncommitted.txt"));
    REQUIRE(!std::filesystem::exists(recovery_stage));
    REQUIRE(!std::filesystem::exists(recovery_backup));
    REQUIRE(!std::filesystem::exists(recovery_journal));
    std::string busy_recovery_detail;
    REQUIRE(!sovereign::archive::ArchiveService::RecoverInterruptedRestore(
        recovery_root, busy_recovery_detail));
    REQUIRE(busy_recovery_detail == "restore_transaction_busy_or_lock_unsafe");
    SovereignHost second_host(recovery_cfg);
    REQUIRE(!second_host.Open());
    recovery_host.Close();
    REQUIRE(sovereign::archive::ArchiveService::RecoverInterruptedRestore(
        recovery_root, busy_recovery_detail));
    std::filesystem::remove_all(recovery_parent, ec);

    // A failure after earlier stores have opened must roll them all back and
    // leave the same host instance safe to reopen.
    const auto rollback_root = std::filesystem::temp_directory_path() / "sov_host_partial_failure";
    std::filesystem::remove_all(rollback_root, ec);
    std::filesystem::create_directories(rollback_root, ec);
    REQUIRE(!ec);
    {
        std::ofstream blocker(rollback_root / "workspace");
        REQUIRE(blocker.good());
        blocker << "not a directory";
    }
    HostConfig rollback_cfg;
    rollback_cfg.data_root = rollback_root;
    SovereignHost rollback_host(rollback_cfg);
    REQUIRE(!rollback_host.Open());
    REQUIRE(!rollback_host.IsOpen());
    std::filesystem::remove(rollback_root / "workspace", ec);
    REQUIRE(!ec);
    REQUIRE(rollback_host.Open());
    REQUIRE(rollback_host.IsOpen());
    rollback_host.Close();
    REQUIRE(!rollback_host.IsOpen());
    rollback_host.Close();

    std::filesystem::remove_all(rollback_root, ec);
    std::filesystem::remove_all(root, ec);
    std::cout << "sovereign_host_smoke_test: OK\n";
    return 0;
}
