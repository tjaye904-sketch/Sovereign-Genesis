#include "sqlite_execution_replay_ledger.hpp"
#include "test_require.hpp"

#include <atomic>
#include <barrier>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sqlite3.h>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>

int main()
{
    using namespace sovereign::cognitive;
    using sovereign::executor::SqliteExecutionReplayLedger;

    const auto root = std::filesystem::temp_directory_path() / "sov_execution_replay_ledger";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    REQUIRE(!ec);
    REQUIRE(chmod(root.c_str(), S_IRWXU) == 0);
    const auto database = (root / "ledger.sqlite3").string();

    ExecutionLedgerKey key;
    key.plan_sha256 = "sha256:" + std::string(64, 'a');
    key.decision_id[0] = 41;

    {
        SqliteExecutionReplayLedger ledger(database);
        REQUIRE(ledger.Ready());
        REQUIRE(ledger.Durable());
        struct stat database_metadata {};
        REQUIRE(stat(database.c_str(), &database_metadata) == 0);
        REQUIRE(S_ISREG(database_metadata.st_mode));
        REQUIRE((database_metadata.st_mode & 0077) == 0);
        REQUIRE(ledger.Read(key).error == ExecutionLedgerError::NotFound);
        REQUIRE(ledger.Claim(key, 2) == ExecutionLedgerError::Ok);
        REQUIRE(ledger.Claim(key, 2) == ExecutionLedgerError::AlreadyClaimed);
        REQUIRE(ledger.Complete(key) == ExecutionLedgerError::InvalidState);

        REQUIRE(ledger.RecordVerifiedStep(
            key, 0, "evidence://step-0", "postcondition matched") == ExecutionLedgerError::Ok);
        REQUIRE(ledger.RecordVerifiedStep(
            key, 0, "evidence://step-0", "postcondition matched") == ExecutionLedgerError::Ok);
        REQUIRE(ledger.RecordVerifiedStep(
            key, 0, "evidence://different", "postcondition matched") == ExecutionLedgerError::Conflict);
        auto state = ledger.Read(key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record.has_value());
        REQUIRE(state.record->state == ExecutionLedgerState::InProgress);
        REQUIRE(state.record->step_count == 2);
        REQUIRE(state.record->next_step_index == 1);
    }

    // Reopening the store models a process restart. An InProgress claim is
    // visible and cannot be replayed automatically.
    {
        SqliteExecutionReplayLedger recovered(database);
        REQUIRE(recovered.Ready());
        auto state = recovered.Read(key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record.has_value());
        REQUIRE(state.record->state == ExecutionLedgerState::InProgress);
        REQUIRE(state.record->next_step_index == 1);
        REQUIRE(state.record->verified_steps.size() == 1);
        REQUIRE(state.record->verified_steps[0].evidence_ref == "evidence://step-0");
        REQUIRE(recovered.Claim(key, 2) == ExecutionLedgerError::AlreadyClaimed);
        REQUIRE(recovered.RecordVerifiedStep(
            key, 1, "evidence://step-1", "postcondition matched") == ExecutionLedgerError::Ok);
        REQUIRE(recovered.Complete(key) == ExecutionLedgerError::Ok);
        state = recovered.Read(key);
        REQUIRE(state.record->state == ExecutionLedgerState::Completed);
        REQUIRE(state.record->next_step_index == 2);
        REQUIRE(state.record->verified_steps.size() == 2);
        REQUIRE(state.record->verified_steps[1].evidence_ref == "evidence://step-1");
        REQUIRE(recovered.Claim(key, 2) == ExecutionLedgerError::AlreadyClaimed);
    }

    ExecutionLedgerKey failed_key;
    failed_key.plan_sha256 = "sha256:" + std::string(64, 'b');
    failed_key.decision_id[0] = 42;
    {
        SqliteExecutionReplayLedger ledger(database);
        REQUIRE(ledger.Claim(failed_key, 1) == ExecutionLedgerError::Ok);
        REQUIRE(ledger.Fail(failed_key, "verification rejected") == ExecutionLedgerError::Ok);
        auto state = ledger.Read(failed_key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record->state == ExecutionLedgerState::Failed);
        REQUIRE(state.record->failure_detail == "verification rejected");
        REQUIRE(ledger.Claim(failed_key, 1) == ExecutionLedgerError::AlreadyClaimed);
    }

    ExecutionLedgerKey indeterminate_key;
    indeterminate_key.plan_sha256 = "sha256:" + std::string(64, 'd');
    indeterminate_key.decision_id[0] = 44;
    {
        SqliteExecutionReplayLedger ledger(database);
        REQUIRE(ledger.Claim(indeterminate_key, 2) == ExecutionLedgerError::Ok);
        REQUIRE(ledger.RecordVerifiedStep(
            indeterminate_key, 0, "evidence://known-step-0", "independent verification passed") ==
            ExecutionLedgerError::Ok);
        REQUIRE(ledger.MarkIndeterminate(
            indeterminate_key, 1, "provider_response_lost_after_invocation") == ExecutionLedgerError::Ok);
        auto state = ledger.Read(indeterminate_key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record.has_value());
        REQUIRE(state.record->state == ExecutionLedgerState::Indeterminate);
        REQUIRE(state.record->indeterminate_step_index == 1);
        REQUIRE(state.record->failure_detail == "provider_response_lost_after_invocation");
        REQUIRE(ledger.Complete(indeterminate_key) == ExecutionLedgerError::InvalidState);
        REQUIRE(ledger.Fail(indeterminate_key, "blind failure") == ExecutionLedgerError::InvalidState);
        REQUIRE(ledger.RecordVerifiedStep(
            indeterminate_key, 1, "evidence://step-1", "not reconciled") == ExecutionLedgerError::InvalidState);
        REQUIRE(ledger.Claim(indeterminate_key, 2) == ExecutionLedgerError::AlreadyClaimed);
    }
    {
        SqliteExecutionReplayLedger recovered(database);
        REQUIRE(recovered.Ready());
        auto state = recovered.Read(indeterminate_key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record->state == ExecutionLedgerState::Indeterminate);
        REQUIRE(state.record->verified_steps.size() == 1);
        REQUIRE(recovered.Claim(indeterminate_key, 2) == ExecutionLedgerError::AlreadyClaimed);
        REQUIRE(recovered.ResolveIndeterminate(
            indeterminate_key, 1, ExecutionIndeterminateResolution::OperationCompleted,
            "evidence://reconciled-step-1", "independent state inspection confirmed completion") ==
            ExecutionLedgerError::Ok);
        state = recovered.Read(indeterminate_key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record->state == ExecutionLedgerState::Completed);
        REQUIRE(state.record->indeterminate_resolution ==
            ExecutionIndeterminateResolution::OperationCompleted);
        REQUIRE(state.record->reconciliation_evidence_ref == "evidence://reconciled-step-1");
        REQUIRE(state.record->verified_steps.size() == 2);
        REQUIRE(state.record->next_step_index == 2);
        REQUIRE(recovered.Claim(indeterminate_key, 2) == ExecutionLedgerError::AlreadyClaimed);
    }

    ExecutionLedgerKey partial_indeterminate_key;
    partial_indeterminate_key.plan_sha256 = "sha256:" + std::string(64, 'e');
    partial_indeterminate_key.decision_id[0] = 45;
    {
        SqliteExecutionReplayLedger ledger(database);
        REQUIRE(ledger.Claim(partial_indeterminate_key, 2) == ExecutionLedgerError::Ok);
        REQUIRE(ledger.MarkIndeterminate(
            partial_indeterminate_key, 0, "provider_response_lost") == ExecutionLedgerError::Ok);
        REQUIRE(ledger.ResolveIndeterminate(
            partial_indeterminate_key, 0, ExecutionIndeterminateResolution::OperationCompleted,
            "evidence://verified-first-step", "operation completed; remaining steps were not resumed") ==
            ExecutionLedgerError::Ok);
        const auto state = ledger.Read(partial_indeterminate_key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record->state == ExecutionLedgerState::Failed);
        REQUIRE(state.record->next_step_index == 1);
        REQUIRE(state.record->indeterminate_resolution ==
            ExecutionIndeterminateResolution::OperationCompleted);
        REQUIRE(state.record->verified_steps.size() == 1);
        REQUIRE(state.record->failure_detail ==
            "indeterminate_operation_completed_but_remaining_steps_not_resumed");
        REQUIRE(ledger.Claim(partial_indeterminate_key, 2) == ExecutionLedgerError::AlreadyClaimed);
    }

    ExecutionLedgerKey finalization_key;
    finalization_key.plan_sha256 = "sha256:" + std::string(64, '8');
    finalization_key.decision_id[0] = 48;
    {
        SqliteExecutionReplayLedger ledger(database);
        REQUIRE(ledger.Claim(finalization_key, 1) == ExecutionLedgerError::Ok);
        REQUIRE(ledger.RecordVerifiedStep(
            finalization_key, 0, "evidence://final-step", "independent verification passed") ==
            ExecutionLedgerError::Ok);
        REQUIRE(ledger.MarkIndeterminate(
            finalization_key, 1, "completion_commit_response_lost") == ExecutionLedgerError::Ok);
        auto state = ledger.Read(finalization_key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record->state == ExecutionLedgerState::Indeterminate);
        REQUIRE(state.record->indeterminate_step_index == 1);
        REQUIRE(ledger.ResolveIndeterminate(
            finalization_key, 1, ExecutionIndeterminateResolution::OperationCompleted,
            "evidence://completion-reconciled", "all steps independently verified and completion confirmed") ==
            ExecutionLedgerError::Ok);
        state = ledger.Read(finalization_key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record->state == ExecutionLedgerState::Completed);
        REQUIRE(state.record->next_step_index == 1);
        REQUIRE(state.record->verified_steps.size() == 1);
        REQUIRE(state.record->indeterminate_resolution ==
            ExecutionIndeterminateResolution::OperationCompleted);
    }

    ExecutionLedgerKey not_completed_key;
    not_completed_key.plan_sha256 = "sha256:" + std::string(64, 'f');
    not_completed_key.decision_id[0] = 46;
    {
        SqliteExecutionReplayLedger ledger(database);
        REQUIRE(ledger.Claim(not_completed_key, 1) == ExecutionLedgerError::Ok);
        REQUIRE(ledger.MarkIndeterminate(
            not_completed_key, 0, "provider_response_lost") == ExecutionLedgerError::Ok);
        REQUIRE(ledger.ResolveIndeterminate(
            not_completed_key, 0, ExecutionIndeterminateResolution::OperationNotCompleted,
            "evidence://verified-no-effect", "independent state inspection found no operation effect") ==
            ExecutionLedgerError::Ok);
        const auto state = ledger.Read(not_completed_key);
        REQUIRE(state.error == ExecutionLedgerError::Ok);
        REQUIRE(state.record->state == ExecutionLedgerState::Failed);
        REQUIRE(state.record->indeterminate_resolution ==
            ExecutionIndeterminateResolution::OperationNotCompleted);
        REQUIRE(state.record->reconciliation_evidence_ref == "evidence://verified-no-effect");
        REQUIRE(ledger.Claim(not_completed_key, 1) == ExecutionLedgerError::AlreadyClaimed);
    }

    // Per-step dispatch intent is persisted before provider invocation. A
    // surviving marker blocks replay and remains reconcilable after restart.
    ExecutionLedgerKey pending_intent_key;
    pending_intent_key.plan_sha256 = "sha256:" + std::string(64, 'c');
    pending_intent_key.decision_id[0] = 47;
    sovereign::cognitive::ExecutionDispatchIntent dispatch_intent;
    dispatch_intent.request_id = "request://dispatch-intent-47";
    dispatch_intent.idempotency_key = "sha256:" + std::string(64, 'd');
    dispatch_intent.adapter_id = "fixture-adapter";
    dispatch_intent.descriptor_sha256 = std::string(64, 'e');
    dispatch_intent.payload_sha256 = std::string(64, 'f');
    dispatch_intent.trust_generation = 7;
    {
        SqliteExecutionReplayLedger ledger(database);
        REQUIRE(ledger.Claim(pending_intent_key, 1) == ExecutionLedgerError::Ok);
        REQUIRE(ledger.RecordDispatchIntent(pending_intent_key, 0, dispatch_intent) ==
            ExecutionLedgerError::Ok);
        auto pending = ledger.Read(pending_intent_key);
        REQUIRE(pending.error == ExecutionLedgerError::Ok);
        REQUIRE(pending.record->state == ExecutionLedgerState::Indeterminate);
        REQUIRE(pending.record->indeterminate_step_index == 0);
        REQUIRE(pending.record->dispatch_intent.has_value());
        REQUIRE(pending.record->dispatch_intent->state ==
            sovereign::cognitive::ExecutionDispatchIntentState::Pending);
        REQUIRE(pending.record->dispatch_intent->idempotency_key ==
            dispatch_intent.idempotency_key);
        REQUIRE(ledger.Claim(pending_intent_key, 1) == ExecutionLedgerError::AlreadyClaimed);
    }
    {
        SqliteExecutionReplayLedger recovered(database);
        auto pending = recovered.Read(pending_intent_key);
        REQUIRE(pending.error == ExecutionLedgerError::Ok);
        REQUIRE(pending.record->state == ExecutionLedgerState::Indeterminate);
        REQUIRE(pending.record->dispatch_intent->request_id == dispatch_intent.request_id);
        REQUIRE(recovered.MarkIndeterminate(
            pending_intent_key, 0, "provider_invocation_outcome_unknown") ==
            ExecutionLedgerError::Ok);
        auto indeterminate = recovered.Read(pending_intent_key);
        REQUIRE(indeterminate.error == ExecutionLedgerError::Ok);
        REQUIRE(indeterminate.record->state == ExecutionLedgerState::Indeterminate);
        REQUIRE(indeterminate.record->dispatch_intent->state ==
            sovereign::cognitive::ExecutionDispatchIntentState::Indeterminate);
        REQUIRE(recovered.ResolveIndeterminate(
            pending_intent_key, 0, ExecutionIndeterminateResolution::OperationNotCompleted,
            "evidence://dispatch-intent-no-effect",
            "independent inspection confirmed the provider operation did not occur") ==
            ExecutionLedgerError::Ok);
        auto reconciled = recovered.Read(pending_intent_key);
        REQUIRE(reconciled.error == ExecutionLedgerError::Ok);
        REQUIRE(reconciled.record->state == ExecutionLedgerState::Failed);
        REQUIRE(reconciled.record->dispatch_intent->state ==
            sovereign::cognitive::ExecutionDispatchIntentState::ReconciledNotCompleted);
        REQUIRE(reconciled.record->indeterminate_resolution ==
            ExecutionIndeterminateResolution::OperationNotCompleted);
    }

    // A verified receipt atomically clears the pending intent; an explicit
    // provider rejection can clear it only through the known-not-dispatched path.
    ExecutionLedgerKey successful_intent_key;
    successful_intent_key.plan_sha256 = "sha256:" + std::string(64, 'b');
    successful_intent_key.decision_id[0] = 48;
    {
        SqliteExecutionReplayLedger ledger(database);
        REQUIRE(ledger.Claim(successful_intent_key, 1) == ExecutionLedgerError::Ok);
        REQUIRE(ledger.RecordDispatchIntent(successful_intent_key, 0, dispatch_intent) ==
            ExecutionLedgerError::Ok);
        REQUIRE(ledger.RecordVerifiedStep(
            successful_intent_key, 0, "evidence://verified-adapter-receipt",
            "independent verification passed") == ExecutionLedgerError::Ok);
        auto verified = ledger.Read(successful_intent_key);
        REQUIRE(verified.error == ExecutionLedgerError::Ok);
        REQUIRE(verified.record->state == ExecutionLedgerState::InProgress);
        REQUIRE(verified.record->next_step_index == 1);
        REQUIRE(!verified.record->dispatch_intent.has_value());
        REQUIRE(verified.record->verified_steps.size() == 1);
        REQUIRE(ledger.Complete(successful_intent_key) == ExecutionLedgerError::Ok);
    }

    ExecutionLedgerKey rejected_intent_key;
    rejected_intent_key.plan_sha256 = "sha256:" + std::string(64, 'a');
    rejected_intent_key.decision_id[0] = 49;
    {
        SqliteExecutionReplayLedger ledger(database);
        REQUIRE(ledger.Claim(rejected_intent_key, 1) == ExecutionLedgerError::Ok);
        REQUIRE(ledger.RecordDispatchIntent(rejected_intent_key, 0, dispatch_intent) ==
            ExecutionLedgerError::Ok);
        REQUIRE(ledger.Fail(rejected_intent_key, "provider_rejected_before_dispatch") ==
            ExecutionLedgerError::Ok);
        auto rejected = ledger.Read(rejected_intent_key);
        REQUIRE(rejected.error == ExecutionLedgerError::Ok);
        REQUIRE(rejected.record->state == ExecutionLedgerState::Failed);
        REQUIRE(!rejected.record->dispatch_intent.has_value());
        REQUIRE(ledger.Claim(rejected_intent_key, 1) == ExecutionLedgerError::AlreadyClaimed);
    }

    // A version-1 database is upgraded additively without discarding its tables.
    const auto legacy_database = (root / "legacy-v1.sqlite3").string();
    sqlite3* legacy = nullptr;
    REQUIRE(sqlite3_open(legacy_database.c_str(), &legacy) == SQLITE_OK);
    const char* legacy_schema =
        "CREATE TABLE execution_sequences ("
        "plan_sha256 TEXT NOT NULL, decision_id BLOB NOT NULL CHECK(length(decision_id)=16),"
        "state INTEGER NOT NULL CHECK(state IN(0,1,2)), step_count INTEGER NOT NULL CHECK(step_count>0),"
        "next_step_index INTEGER NOT NULL CHECK(next_step_index>=0 AND next_step_index<=step_count),"
        "failure_detail TEXT NOT NULL DEFAULT '', created_at_unix INTEGER NOT NULL, updated_at_unix INTEGER NOT NULL,"
        "PRIMARY KEY(plan_sha256, decision_id));"
        "CREATE TABLE execution_step_receipts ("
        "plan_sha256 TEXT NOT NULL, decision_id BLOB NOT NULL CHECK(length(decision_id)=16),"
        "step_index INTEGER NOT NULL CHECK(step_index>=0), evidence_ref TEXT NOT NULL,"
        "verification_detail TEXT NOT NULL, created_at_unix INTEGER NOT NULL,"
        "PRIMARY KEY(plan_sha256, decision_id, step_index),"
        "FOREIGN KEY(plan_sha256, decision_id) REFERENCES execution_sequences(plan_sha256, decision_id));"
        "INSERT INTO execution_sequences(plan_sha256, decision_id, state, step_count, next_step_index, "
        "failure_detail, created_at_unix, updated_at_unix) VALUES("
        "'sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa', zeroblob(16), "
        "0, 2, 1, '', 100, 101);"
        "INSERT INTO execution_step_receipts(plan_sha256, decision_id, step_index, evidence_ref, "
        "verification_detail, created_at_unix) VALUES("
        "'sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa', zeroblob(16), "
        "0, 'evidence://legacy-step-0', 'legacy verification passed', 101);"
        "PRAGMA user_version=1;";
    REQUIRE(sqlite3_exec(legacy, legacy_schema, nullptr, nullptr, nullptr) == SQLITE_OK);
    REQUIRE(sqlite3_close(legacy) == SQLITE_OK);
    REQUIRE(chmod(legacy_database.c_str(), S_IRUSR | S_IWUSR) == 0);
    {
        SqliteExecutionReplayLedger migrated(legacy_database);
        REQUIRE(migrated.Ready());
        ExecutionLedgerKey preserved_key;
        preserved_key.plan_sha256 = "sha256:" + std::string(64, 'a');
        const auto preserved = migrated.Read(preserved_key);
        REQUIRE(preserved.error == ExecutionLedgerError::Ok);
        REQUIRE(preserved.record.has_value());
        REQUIRE(preserved.record->state == ExecutionLedgerState::InProgress);
        REQUIRE(preserved.record->step_count == 2);
        REQUIRE(preserved.record->next_step_index == 1);
        REQUIRE(preserved.record->verified_steps.size() == 1);
        REQUIRE(preserved.record->verified_steps[0].evidence_ref == "evidence://legacy-step-0");
        REQUIRE(migrated.Claim(preserved_key, 2) == ExecutionLedgerError::AlreadyClaimed);

        ExecutionLedgerKey migrated_key;
        migrated_key.plan_sha256 = "sha256:" + std::string(64, '9');
        migrated_key.decision_id[0] = 49;
        REQUIRE(migrated.Claim(migrated_key, 1) == ExecutionLedgerError::Ok);
    }
    sqlite3* migrated_db = nullptr;
    REQUIRE(sqlite3_open(legacy_database.c_str(), &migrated_db) == SQLITE_OK);
    sqlite3_stmt* version_statement = nullptr;
    REQUIRE(sqlite3_prepare_v2(migrated_db, "PRAGMA user_version;", -1,
        &version_statement, nullptr) == SQLITE_OK);
    REQUIRE(sqlite3_step(version_statement) == SQLITE_ROW);
    REQUIRE(sqlite3_column_int(version_statement, 0) == 2);
    sqlite3_finalize(version_statement);
    REQUIRE(sqlite3_close(migrated_db) == SQLITE_OK);

    {
        ExecutionLedgerKey concurrent_key;
        concurrent_key.plan_sha256 = "sha256:" + std::string(64, 'c');
        concurrent_key.decision_id[0] = 43;
        SqliteExecutionReplayLedger first(database);
        SqliteExecutionReplayLedger second(database);
        REQUIRE(first.Ready());
        REQUIRE(second.Ready());
        std::atomic<int> claimed{0};
        std::atomic<int> replay_rejected{0};
        std::barrier start_gate(3);
        std::thread one([&] {
            start_gate.arrive_and_wait();
            const auto result = first.Claim(concurrent_key, 1);
            if (result == ExecutionLedgerError::Ok)
                ++claimed;
            else if (result == ExecutionLedgerError::AlreadyClaimed)
                ++replay_rejected;
        });
        std::thread two([&] {
            start_gate.arrive_and_wait();
            const auto result = second.Claim(concurrent_key, 1);
            if (result == ExecutionLedgerError::Ok)
                ++claimed;
            else if (result == ExecutionLedgerError::AlreadyClaimed)
                ++replay_rejected;
        });
        start_gate.arrive_and_wait();
        one.join();
        two.join();
        REQUIRE(claimed == 1);
        REQUIRE(replay_rejected == 1);
    }

    // Symlink database paths fail closed rather than following an attacker-
    // controlled target.
    const auto target = root / "target.db";
    const auto link = root / "linked.db";
    {
        std::ofstream create(target);
        create << "not a database";
    }
    REQUIRE(symlink(target.c_str(), link.c_str()) == 0);
    {
        SqliteExecutionReplayLedger symlink_store(link.string());
        REQUIRE(!symlink_store.Ready());
    }

    {
        SqliteExecutionReplayLedger closed_store(database);
        REQUIRE(closed_store.Ready());
        closed_store.Close();
        const auto closed_read = closed_store.Read(key);
        REQUIRE(closed_read.error == ExecutionLedgerError::StorageFailure);
        REQUIRE(!closed_read.record.has_value());
    }

    const auto insecure_parent = root / "insecure";
    std::filesystem::create_directory(insecure_parent, ec);
    REQUIRE(!ec);
    REQUIRE(chmod(insecure_parent.c_str(), S_IRWXU | S_IRGRP | S_IXGRP |
        S_IROTH | S_IXOTH) == 0);
    {
        SqliteExecutionReplayLedger insecure_store(
            (insecure_parent / "ledger.sqlite3").string());
        REQUIRE(!insecure_store.Ready());
    }

    std::filesystem::remove_all(root, ec);
    std::cout << "execution_replay_ledger_smoke_test: OK\n";
    return 0;
}
