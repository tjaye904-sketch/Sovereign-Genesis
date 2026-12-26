
#include "archive_service.hpp"
#include "secure_archive.hpp"
#include "test_require.hpp"
#include "memory_engine.hpp"
#include "node_registry.hpp"
#include "workspace_service.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif
using namespace sovereign::archive;

namespace {
int FailSecureRandom(unsigned char*, int) { return 0; }
}

namespace {
std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input),
      std::istreambuf_iterator<char>());
}
}

int main(){
  REQUIRE(sovereign::archive::detail::IsSafeArchiveEntry("state/", true, false, false, false));
  REQUIRE(sovereign::archive::detail::IsSafeArchiveEntry("state/workspace/data", false, true, false, false));
  REQUIRE(!sovereign::archive::detail::IsSafeArchiveEntry("../outside", false, true, false, false));
  REQUIRE(!sovereign::archive::detail::IsSafeArchiveEntry("state/../../outside", false, true, false, false));
  REQUIRE(!sovereign::archive::detail::IsSafeArchiveEntry("/absolute/path", false, true, false, false));
  REQUIRE(!sovereign::archive::detail::IsSafeArchiveEntry("C:\\outside", false, true, false, false));
  REQUIRE(!sovereign::archive::detail::IsSafeArchiveEntry("state/link", false, true, true, false));
  REQUIRE(!sovereign::archive::detail::IsSafeArchiveEntry("state/hardlink", false, true, false, true));
  REQUIRE(!sovereign::archive::detail::IsSafeArchiveEntry("state/device", false, false, false, false));
  REQUIRE(!sovereign::archive::detail::IsSafeArchiveEntry("outside/file", false, true, false, false));
  auto dir=std::filesystem::temp_directory_path()/"sov_arch_test";
  std::error_code ec; std::filesystem::remove_all(dir,ec);
  ArtifactId id{};
  { ArchiveService a; REQUIRE(a.Open(dir)==ArchiveError::Ok);
    Artifact art; art.content_hash="abc123"; art.label="build-evidence";
    auto s=a.Store(art); REQUIRE(s.Ok()); id=s.value;
    REQUIRE(a.Get(id).value.label=="build-evidence"); a.Close(); }
  { ArchiveService a; REQUIRE(a.Open(dir)==ArchiveError::Ok);
    REQUIRE(a.Get(id).value.content_hash=="abc123"); a.Close(); }
  std::filesystem::remove_all(dir,ec);

  const auto entropy_failure_dir = dir / "entropy-failure";
  {
    ArchiveService archive(&FailSecureRandom);
    REQUIRE(archive.Open(entropy_failure_dir) == ArchiveError::Ok);
    Artifact artifact;
    artifact.content_hash = "entropy-failure";
    const auto stored = archive.Store(artifact);
    REQUIRE(!stored.Ok());
    REQUIRE(stored.error == ArchiveError::EntropyUnavailable);
    const auto listed = archive.List();
    REQUIRE(listed.Ok());
    REQUIRE(listed.value.empty());
    REQUIRE(!std::filesystem::exists(entropy_failure_dir / "artifacts.dat"));
    archive.Close();
  }

  const auto migration_root = dir / "source";
  std::filesystem::create_directories(migration_root / "workspace", ec);
  std::filesystem::create_directories(migration_root / "audit", ec);
  std::filesystem::create_directories(migration_root / "node", ec);
  std::filesystem::create_directories(migration_root / "memory", ec);
  std::filesystem::create_directories(migration_root / "secrets", ec);
  std::filesystem::create_directories(migration_root / "governance" / "private-keys", ec);
  REQUIRE(!ec);
  {
    std::ofstream(migration_root / "workspace" / "workspaces.dat")
        << "00000000000000000000000000000001|Alpha Workspace|development|0|1|free-form\n"
        << "00000000000000000000000000000002|Beta Workspace|development|0|2|normal\n";
    std::ofstream(migration_root / "node" / "nodes.dat")
        << "00000000000000000000000000000003|alpha-node|1|1|123|local|alpha-workspace|"
        << "host.cli|1|alpha-workspace|profiles/alpha|data/alpha|1|0|nixos|24.11|"
        << "container|tools/alpha|environments/alpha|1|single-machine||"
        << "workspace-alpha|0\n";
    std::ofstream(migration_root / "memory" / "records.dat")
        << "00000000000000000000000000000004|00000000000000000000000000000000|123|"
        << "migration|migration-memory-marker|0.75|456|9|manual|owner-a|alpha-workspace|"
        << "manual_self_report|0.91|durable|consent-a|owner-only|retain-until-owner-delete|"
        << "consent_state=granted|deletion_state=active\n";
    std::ofstream(migration_root / "audit" / "audit.dat")
        << "portable-audit-state-marker\n";
    std::ofstream(migration_root / "secrets" / "credentials.dat") << "secret-marker-not-exported\n";
    std::ofstream(migration_root / "governance" / "private-keys" / "owner.key")
        << "private-marker-not-exported\n";
    std::ofstream(migration_root / "governance" / "policy.dat") << "governed state\n";
  }
  const auto core_snapshot = dir / "core-snapshot";
  const auto core_created = ArchiveService::CreateCoreSnapshot(
      migration_root, core_snapshot, "core recovery phrase");
  if (!core_created.ok) std::cerr << "core snapshot create detail=" << core_created.detail << "\\n";
  REQUIRE(core_created.ok);
  REQUIRE(std::filesystem::exists(core_snapshot / "snapshot.sov"));
  const auto core_verified = ArchiveService::VerifyCoreSnapshot(
      core_snapshot, "core recovery phrase");
  if (!core_verified.ok) std::cerr << "core snapshot verify detail=" << core_verified.detail << "\\n";
  REQUIRE(core_verified.ok);
  const auto core_target = dir / "core-restored";
  const auto core_restored = ArchiveService::RestoreCoreSnapshot(
      core_snapshot, core_target, "core recovery phrase");
  REQUIRE(core_restored.ok);
  REQUIRE(ReadFile(core_target / "secrets" / "credentials.dat") == "secret-marker-not-exported\n");
  REQUIRE(!ArchiveService::VerifyCoreSnapshot(core_snapshot, "wrong phrase").ok);

  const auto core_tampered = dir / "core-snapshot-tampered";
  std::filesystem::create_directories(core_tampered, ec);
  auto core_payload = ReadFile(core_snapshot / "snapshot.sov");
  REQUIRE(!core_payload.empty());
  core_payload.back() = static_cast<char>(core_payload.back() ^ 0x01);
  { std::ofstream out(core_tampered / "snapshot.sov", std::ios::binary); out.write(
      core_payload.data(), static_cast<std::streamsize>(core_payload.size())); }
  REQUIRE(!ArchiveService::VerifyCoreSnapshot(core_tampered, "core recovery phrase").ok);
  const auto core_rejected_target = dir / "core-rejected-restore";
  REQUIRE(!ArchiveService::RestoreCoreSnapshot(
      core_tampered, core_rejected_target, "core recovery phrase").ok);
  REQUIRE(!std::filesystem::exists(core_rejected_target));

  const auto external_marker = dir / "external-secret.txt";
  std::ofstream(external_marker) << "external-secret-must-not-follow";
  std::filesystem::create_symlink(external_marker, migration_root / "workspace" / "external-link", ec);
  REQUIRE(!ec);

  const auto partial_target = dir / "partial-write-target.txt";
  std::ofstream(partial_target) << "must-not-be-overwritten";
  const auto partial_output = dir / "partial-symlink.sov";
  const auto partial_path = std::filesystem::path(partial_output.string() + ".partial");
  std::filesystem::create_symlink(partial_target, partial_path, ec);
  REQUIRE(!ec);
  const auto partial_rejected = ArchiveService::CreateMigrationBundle(
      migration_root, partial_output, "correct horse battery staple", {"alpha-workspace"});
  REQUIRE(partial_rejected.ok);
  REQUIRE(std::filesystem::exists(partial_output));
  REQUIRE(ReadFile(partial_target) == "must-not-be-overwritten");
  REQUIRE(std::filesystem::is_symlink(partial_path));
  std::filesystem::remove(partial_path, ec);
  REQUIRE(!ec);

  const auto bundle = dir / "migration.sov";
  const auto created = ArchiveService::CreateMigrationBundle(
      migration_root, bundle, "correct horse battery staple", {"alpha-workspace"});
  if (!created.ok && created.detail == "openssl_unavailable")
    std::cerr << "OpenSSL is required for migration bundle tests\n";
  if (!created.ok) std::cerr << "migration create detail=" << created.detail << "\n";
  REQUIRE(created.ok);
  REQUIRE(created.file_count == 5);
  REQUIRE(created.secrets_excluded >= 2);
  const auto verified = ArchiveService::VerifyMigrationBundle(bundle, "correct horse battery staple");
  if (!verified.ok) std::cerr << "migration verify detail=" << verified.detail << "\n";
  REQUIRE(verified.ok);
  REQUIRE(verified.manifest_checksum == created.manifest_checksum);

  auto write_restore_journal = [&](const std::filesystem::path& target_path,
                                   const std::filesystem::path& stage_path,
                                   const std::filesystem::path& backup_path,
                                   bool had_target, const std::string& phase) {
    const auto journal_path = target_path.parent_path() /
        ("." + target_path.filename().string() + ".sovereign-restore.journal");
    std::ofstream journal(journal_path, std::ios::trunc);
    journal << "SOVEREIGN_RESTORE_TXN_V1\n"
            << "stage=" << stage_path.filename().string() << "\n"
            << "backup=" << (had_target ? backup_path.filename().string() : "-") << "\n"
            << "had_target=" << (had_target ? "1" : "0") << "\n"
            << "phase=" << phase << "\n";
    REQUIRE(journal.good());
    return journal_path;
  };

  std::string recovery_detail;
  const auto no_journal_target = dir / "no-journal-target";
  REQUIRE(ArchiveService::RecoverInterruptedRestore(no_journal_target, recovery_detail));
  REQUIRE(recovery_detail == "no_interrupted_restore");

  const auto recover_old_target = dir / "recover-old-target";
  const auto recover_old_stage = dir / "recover-old-target.restore-fixture";
  const auto recover_old_backup = dir / "recover-old-target.backup-fixture";
  std::filesystem::create_directories(recover_old_target);
  std::ofstream(recover_old_target / "old-state.txt") << "old-state";
  std::filesystem::create_directories(recover_old_stage);
  std::ofstream(recover_old_stage / "uncommitted-state.txt") << "uncommitted";
  std::filesystem::rename(recover_old_target, recover_old_backup);
  const auto recover_old_journal = write_restore_journal(
      recover_old_target, recover_old_stage, recover_old_backup, true, "old_moved");
  REQUIRE(ArchiveService::RecoverInterruptedRestore(recover_old_target, recovery_detail));
  REQUIRE(recovery_detail == "interrupted_restore_rolled_back");
  REQUIRE(ReadFile(recover_old_target / "old-state.txt") == "old-state");
  REQUIRE(!std::filesystem::exists(recover_old_target / "uncommitted-state.txt"));
  REQUIRE(!std::filesystem::exists(recover_old_stage));
  REQUIRE(!std::filesystem::exists(recover_old_backup));
  REQUIRE(!std::filesystem::exists(recover_old_journal));

  const auto recover_new_target = dir / "recover-new-target";
  const auto recover_new_stage = dir / "recover-new-target.restore-fixture";
  const auto recover_new_backup = dir / "recover-new-target.backup-fixture";
  std::filesystem::create_directories(recover_new_target);
  std::ofstream(recover_new_target / "new-state.txt") << "new-state";
  std::filesystem::create_directories(recover_new_backup);
  std::ofstream(recover_new_backup / "old-state.txt") << "old-state";
  const auto recover_new_journal = write_restore_journal(
      recover_new_target, recover_new_stage, recover_new_backup, true, "new_installed");
  REQUIRE(ArchiveService::RecoverInterruptedRestore(recover_new_target, recovery_detail));
  REQUIRE(recovery_detail == "interrupted_restore_finalized");
  REQUIRE(ReadFile(recover_new_target / "new-state.txt") == "new-state");
  REQUIRE(!std::filesystem::exists(recover_new_backup));
  REQUIRE(!std::filesystem::exists(recover_new_journal));

  const auto recover_rename_window_target = dir / "recover-rename-window-target";
  const auto recover_rename_window_stage = dir / "recover-rename-window-target.restore-fixture";
  const auto recover_rename_window_backup = dir / "recover-rename-window-target.backup-fixture";
  std::filesystem::create_directories(recover_rename_window_target);
  std::ofstream(recover_rename_window_target / "new-state.txt") << "uncommitted-new-state";
  std::filesystem::create_directories(recover_rename_window_backup);
  std::ofstream(recover_rename_window_backup / "old-state.txt") << "old-state";
  const auto recover_rename_window_journal = write_restore_journal(
      recover_rename_window_target, recover_rename_window_stage,
      recover_rename_window_backup, true, "old_moved");
  REQUIRE(ArchiveService::RecoverInterruptedRestore(recover_rename_window_target, recovery_detail));
  REQUIRE(ReadFile(recover_rename_window_target / "old-state.txt") == "old-state");
  REQUIRE(!std::filesystem::exists(recover_rename_window_target / "new-state.txt"));
  REQUIRE(!std::filesystem::exists(recover_rename_window_backup));
  REQUIRE(!std::filesystem::exists(recover_rename_window_journal));

  const auto recover_new_installed_missing_target = dir / "recover-new-installed-missing-target";
  const auto recover_new_installed_missing_stage = dir / "recover-new-installed-missing-target.restore-fixture";
  const auto recover_new_installed_missing_backup = dir / "recover-new-installed-missing-target.backup-fixture";
  std::filesystem::create_directories(recover_new_installed_missing_backup);
  std::ofstream(recover_new_installed_missing_backup / "old-state.txt") << "old-state";
  const auto recover_new_installed_missing_journal = write_restore_journal(
      recover_new_installed_missing_target, recover_new_installed_missing_stage,
      recover_new_installed_missing_backup, true, "new_installed");
  REQUIRE(ArchiveService::RecoverInterruptedRestore(
      recover_new_installed_missing_target, recovery_detail));
  REQUIRE(ReadFile(recover_new_installed_missing_target / "old-state.txt") == "old-state");
  REQUIRE(!std::filesystem::exists(recover_new_installed_missing_backup));
  REQUIRE(!std::filesystem::exists(recover_new_installed_missing_journal));

  const auto recover_prepared_target = dir / "recover-prepared-target";
  const auto recover_prepared_stage = dir / "recover-prepared-target.restore-fixture";
  const auto recover_prepared_backup = dir / "recover-prepared-target.backup-fixture";
  std::filesystem::create_directories(recover_prepared_target);
  std::ofstream(recover_prepared_target / "old-state.txt") << "old-state";
  std::filesystem::create_directories(recover_prepared_stage);
  const auto recover_prepared_journal = write_restore_journal(
      recover_prepared_target, recover_prepared_stage, recover_prepared_backup, true, "prepared");
  REQUIRE(ArchiveService::RecoverInterruptedRestore(recover_prepared_target, recovery_detail));
  REQUIRE(ReadFile(recover_prepared_target / "old-state.txt") == "old-state");
  REQUIRE(!std::filesystem::exists(recover_prepared_stage));
  REQUIRE(!std::filesystem::exists(recover_prepared_journal));

  const auto recover_missing_target = dir / "recover-missing-target";
  const auto recover_missing_stage = dir / "recover-missing-target.restore-fixture";
  const auto recover_missing_backup = dir / "recover-missing-target.backup-fixture";
  std::filesystem::create_directories(recover_missing_backup);
  std::ofstream(recover_missing_backup / "old-state.txt") << "old-state";
  std::filesystem::create_directories(recover_missing_stage);
  const auto recover_missing_journal = write_restore_journal(
      recover_missing_target, recover_missing_stage, recover_missing_backup, true, "prepared");
  REQUIRE(ArchiveService::RecoverInterruptedRestore(recover_missing_target, recovery_detail));
  REQUIRE(ReadFile(recover_missing_target / "old-state.txt") == "old-state");
  REQUIRE(!std::filesystem::exists(recover_missing_stage));
  REQUIRE(!std::filesystem::exists(recover_missing_backup));
  REQUIRE(!std::filesystem::exists(recover_missing_journal));

  const auto recover_new_empty_target = dir / "recover-new-empty-target";
  const auto recover_new_empty_stage = dir / "recover-new-empty-target.restore-fixture";
  const auto recover_new_empty_backup = dir / "recover-new-empty-target.backup-fixture";
  std::filesystem::create_directories(recover_new_empty_stage);
  const auto recover_new_empty_journal = write_restore_journal(
      recover_new_empty_target, recover_new_empty_stage, recover_new_empty_backup, false, "prepared");
  REQUIRE(ArchiveService::RecoverInterruptedRestore(recover_new_empty_target, recovery_detail));
  REQUIRE(!std::filesystem::exists(recover_new_empty_target));
  REQUIRE(!std::filesystem::exists(recover_new_empty_stage));
  REQUIRE(!std::filesystem::exists(recover_new_empty_journal));

  const auto malformed_target = dir / "recover-malformed-target";
  const auto malformed_journal = dir / ".recover-malformed-target.sovereign-restore.journal";
  { std::ofstream out(malformed_journal); out << "SOVEREIGN_RESTORE_TXN_V1\nstage=../escape\nbackup=-\nhad_target=0\nphase=prepared\n"; }
  REQUIRE(!ArchiveService::RecoverInterruptedRestore(malformed_target, recovery_detail));
  REQUIRE(std::filesystem::exists(malformed_journal));

  const auto auto_recover_target = dir / "auto-recover-target";
  const auto auto_recover_stage = dir / "auto-recover-target.restore-fixture";
  const auto auto_recover_backup = dir / "auto-recover-target.backup-fixture";
  std::filesystem::create_directories(auto_recover_target);
  std::ofstream(auto_recover_target / "preexisting.txt") << "preserved-through-recovery";
  std::filesystem::create_directories(auto_recover_stage);
  std::ofstream(auto_recover_stage / "uncommitted.txt") << "discard";
  std::filesystem::rename(auto_recover_target, auto_recover_backup);
  const auto auto_recover_journal = write_restore_journal(
      auto_recover_target, auto_recover_stage, auto_recover_backup, true, "old_moved");
  const auto auto_recovered_restore = ArchiveService::RestoreMigrationBundle(
      bundle, "correct horse battery staple", auto_recover_target);
  REQUIRE(auto_recovered_restore.ok);
  REQUIRE(ReadFile(auto_recover_target / "preexisting.txt") == "preserved-through-recovery");
  REQUIRE(std::filesystem::exists(auto_recover_target / "workspace" / "workspaces.dat"));
  REQUIRE(!std::filesystem::exists(auto_recover_stage));
  REQUIRE(!std::filesystem::exists(auto_recover_backup));
  REQUIRE(!std::filesystem::exists(auto_recover_journal));

#ifndef _WIN32
  const std::vector<std::string> crash_points = {
      "prepared", "target_moved", "old_moved", "stage_installed",
      "new_installed", "backup_removed", "journal_removed"};
  const auto crash_temp_root = dir / "crash-temp";
  std::filesystem::create_directories(crash_temp_root, ec);
  REQUIRE(!ec);
  for (const auto& crash_point : crash_points) {
    const auto crash_target = dir / ("crash-" + crash_point);
    std::filesystem::create_directories(crash_target, ec);
    REQUIRE(!ec);
    std::ofstream(crash_target / "preexisting.txt") << "preserve-crash-state";
    const pid_t child = ::fork();
    REQUIRE(child >= 0);
    if (child == 0) {
      (void)::setenv("TMPDIR", crash_temp_root.c_str(), 1);
      (void)::setenv("SOVEREIGN_TEST_RESTORE_CRASH_AT", crash_point.c_str(), 1);
      (void)ArchiveService::RestoreMigrationBundle(
          bundle, "correct horse battery staple", crash_target);
      ::_exit(0);
    }
    int status = 0;
    REQUIRE(::waitpid(child, &status, 0) == child);
    REQUIRE(WIFEXITED(status));
    REQUIRE(WEXITSTATUS(status) == 197);
    std::filesystem::remove_all(crash_temp_root, ec);
    REQUIRE(!ec);
    std::filesystem::create_directories(crash_temp_root, ec);
    REQUIRE(!ec);
    std::string crash_recovery_detail;
    REQUIRE(ArchiveService::RecoverInterruptedRestore(crash_target, crash_recovery_detail));
    REQUIRE(std::filesystem::exists(crash_target / "preexisting.txt"));
    REQUIRE(ReadFile(crash_target / "preexisting.txt") == "preserve-crash-state");
    REQUIRE(std::filesystem::exists(crash_target / "workspace" / "workspaces.dat")
        == (crash_point == "new_installed" || crash_point == "backup_removed" ||
            crash_point == "journal_removed"));
    const auto crash_journal = dir /
        ("." + crash_target.filename().string() + ".sovereign-restore.journal");
    REQUIRE(!std::filesystem::exists(crash_journal));
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
      const auto name = entry.path().filename().string();
      REQUIRE(name.rfind(crash_target.filename().string() + ".restore-", 0) != 0);
      REQUIRE(name.rfind(crash_target.filename().string() + ".backup-", 0) != 0);
    }
  }
#endif

  const auto rejected = ArchiveService::VerifyMigrationBundle(bundle, "wrong passphrase");
  REQUIRE(!rejected.ok);
  const auto target = dir / "restored";
  std::filesystem::create_directories(target);
  std::ofstream(target / "preexisting.txt") << "preserve-existing-state";
  const auto restored = ArchiveService::RestoreMigrationBundle(
      bundle, "correct horse battery staple", target);
  REQUIRE(restored.ok);
  REQUIRE(ReadFile(target / "preexisting.txt") == "preserve-existing-state");
  REQUIRE(!std::filesystem::exists(target / "workspace" / "external-link"));
  REQUIRE(std::filesystem::exists(target / "workspace" / "workspaces.dat"));
  REQUIRE(std::filesystem::exists(target / "node" / "nodes.dat"));
  REQUIRE(std::filesystem::exists(target / "memory" / "records.dat"));
  REQUIRE(std::filesystem::exists(target / "audit" / "audit.dat"));
  REQUIRE(std::filesystem::exists(target / "governance" / "policy.dat"));
  REQUIRE(!std::filesystem::exists(target / "secrets"));
  REQUIRE(!std::filesystem::exists(target / "governance" / "private-keys"));
  const auto external_target = dir / "external-target";
  std::filesystem::create_directories(external_target, ec);
  std::ofstream(external_target / "sentinel.txt") << "do-not-overwrite";
  const auto symlink_target = dir / "restore-through-symlink";
  std::filesystem::create_directory_symlink(external_target, symlink_target, ec);
  REQUIRE(!ec);
  REQUIRE(!ArchiveService::RestoreMigrationBundle(
      bundle, "correct horse battery staple", symlink_target).ok);
  REQUIRE(ReadFile(external_target / "sentinel.txt") == "do-not-overwrite");
  const auto workspace_state = ReadFile(target / "workspace" / "workspaces.dat");
  REQUIRE(workspace_state.find("Alpha Workspace") != std::string::npos);
  REQUIRE(workspace_state.find("|free-form") != std::string::npos);
  REQUIRE(workspace_state.find("Beta Workspace") == std::string::npos);
  REQUIRE(ReadFile(target / "audit" / "audit.dat") == "portable-audit-state-marker\n");
  {
    sovereign::workspace::WorkspaceService workspaces;
    REQUIRE(workspaces.Open(target / "workspace") == sovereign::workspace::WorkspaceError::Ok);
    const auto restored_workspace = workspaces.FindByName("Alpha Workspace");
    REQUIRE(restored_workspace.Ok());
    REQUIRE(restored_workspace.value.interaction_mode ==
        sovereign::workspace::WorkspaceInteractionMode::FreeForm);
    workspaces.Close();
  }
  {
    sovereign::node::NodeRegistry nodes;
    REQUIRE(nodes.Open(target) == sovereign::node::NodeError::Ok);
    const auto restored_node = nodes.FindByName("alpha-node");
    REQUIRE(restored_node.Ok());
    const auto contract = nodes.GetLocalNodeContract(restored_node.value.id);
    REQUIRE(contract.Ok());
    REQUIRE(contract.value.workspace_slug == "alpha-workspace");
    REQUIRE(contract.value.profile_path == "profiles/alpha");
    REQUIRE(contract.value.data_dir == "data/alpha");
    REQUIRE(contract.value.network_none);
    REQUIRE(!contract.value.authority);
    REQUIRE(contract.value.operating_system == "nixos");
    REQUIRE(contract.value.os_version == "24.11");
    REQUIRE(contract.value.storage_identity == "workspace-alpha");
    nodes.Close();
  }
  {
    sovereign::memory::MemoryEngine memory;
    REQUIRE(memory.Open(target / "memory") == sovereign::memory::MemoryError::Ok);
    const auto records = memory.ListAll();
    REQUIRE(records.Ok());
    REQUIRE(records.value.size() == 1);
    const auto& record = records.value.front();
    REQUIRE(record.body == "migration-memory-marker");
    REQUIRE(record.metadata.provenance == "manual");
    REQUIRE(record.metadata.owner == "owner-a");
    REQUIRE(record.metadata.workspace == "alpha-workspace");
    REQUIRE(record.metadata.source_type == "manual_self_report");
    REQUIRE(record.metadata.confidence == 0.91);
    REQUIRE(record.metadata.retention_class == sovereign::memory::RetentionClass::Durable);
    REQUIRE(record.metadata.consent_basis == "consent-a");
    REQUIRE(record.metadata.access_scope == "owner-only");
    REQUIRE(record.metadata.deletion_behavior == "retain-until-owner-delete");
    REQUIRE(record.metadata.consent_state == sovereign::memory::MemoryConsentState::Granted);
    REQUIRE(record.metadata.deletion_state == sovereign::memory::MemoryDeletionState::Active);
    memory.Close();
  }

  const auto rejected_target = dir / "wrong-passphrase-restore";
  const auto rejected_restore = ArchiveService::RestoreMigrationBundle(
      bundle, "wrong passphrase", rejected_target);
  REQUIRE(!rejected_restore.ok);
  REQUIRE(!std::filesystem::exists(rejected_target));

  const auto payload = ReadFile(bundle);
  REQUIRE(payload.find("secret-marker-not-exported") == std::string::npos);
  REQUIRE(payload.find("private-marker-not-exported") == std::string::npos);
  REQUIRE(payload.find(migration_root.string()) == std::string::npos);
  REQUIRE(payload.find("SOVEREIGN_MIGRATION_BUNDLE_V2") == 0);
  REQUIRE(payload.find("cipher=AES-256-GCM") != std::string::npos);
  REQUIRE(payload.find("kdf=PBKDF2-HMAC-SHA256") != std::string::npos);

  const auto tampered_bundle = dir / "tampered.sov";
  auto tampered_payload = payload;
  REQUIRE(!tampered_payload.empty());
  tampered_payload.back() = static_cast<char>(tampered_payload.back() ^ 0x01);
  { std::ofstream out(tampered_bundle, std::ios::binary); out.write(
      tampered_payload.data(), static_cast<std::streamsize>(tampered_payload.size())); }
  REQUIRE(!ArchiveService::VerifyMigrationBundle(
      tampered_bundle, "correct horse battery staple").ok);
  const auto tampered_target = dir / "tampered-restore";
  REQUIRE(!ArchiveService::RestoreMigrationBundle(
      tampered_bundle, "correct horse battery staple", tampered_target).ok);
  REQUIRE(!std::filesystem::exists(tampered_target));

  const auto edited_manifest = dir / "edited-manifest.sov";
  auto edited_payload = payload;
  const auto files_field = edited_payload.find("\nfiles=");
  REQUIRE(files_field != std::string::npos);
  edited_payload[files_field + 7] = '9';
  { std::ofstream out(edited_manifest, std::ios::binary); out.write(
      edited_payload.data(), static_cast<std::streamsize>(edited_payload.size())); }
  REQUIRE(!ArchiveService::VerifyMigrationBundle(
      edited_manifest, "correct horse battery staple").ok);

  const auto legacy_bundle = dir / "legacy-v1.sov";
  { std::ofstream out(legacy_bundle, std::ios::binary); out << "SOVEREIGN_MIGRATION_BUNDLE_V1\nlegacy"; }
  REQUIRE(!ArchiveService::VerifyMigrationBundle(
      legacy_bundle, "correct horse battery staple").ok);

  const auto truncated_bundle = dir / "truncated.sov";
  { std::ofstream out(truncated_bundle, std::ios::binary); out.write(
      payload.data(), static_cast<std::streamsize>(payload.size() - 1)); }
  REQUIRE(!ArchiveService::VerifyMigrationBundle(
      truncated_bundle, "correct horse battery staple").ok);
  std::filesystem::remove_all(dir,ec);
  std::cout<<"archive_service_smoke_test: OK\n"; return 0;
}
