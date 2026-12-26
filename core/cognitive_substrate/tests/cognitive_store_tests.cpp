#include "sovereign/cognitive_store.hpp"
#include <sqlite3.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
namespace {
void require(bool ok, const std::string& message) { if (!ok) throw std::runtime_error(message); }
template<class F> void require_throws(F&& fn, const std::string& message) {
    bool threw = false; try { fn(); } catch (const std::exception&) { threw = true; }
    require(threw, message);
}
class TempDir {
public:
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() / ("sovereign-core-" + std::to_string(stamp));
        std::filesystem::create_directories(path_);
    }
    ~TempDir() { std::error_code error; std::filesystem::remove_all(path_, error); }
    const std::filesystem::path& path() const { return path_; }
private: std::filesystem::path path_;
};
void tamper(const std::filesystem::path& path) {
    sqlite3* db = nullptr; const auto name = path.string();
    require(sqlite3_open(name.c_str(), &db) == SQLITE_OK, "open tamper fixture");
    char* error = nullptr;
    const int result = sqlite3_exec(db,
        "DROP TRIGGER event_journal_no_update;"
        "UPDATE event_journal SET payload_json='{\"tampered\":true}' WHERE sequence=1;"
        "CREATE TRIGGER event_journal_no_update BEFORE UPDATE ON event_journal BEGIN "
        "SELECT RAISE(ABORT,'event journal is append-only'); END;",
        nullptr, nullptr, &error);
    const std::string detail = error ? error : ""; sqlite3_free(error); sqlite3_close(db);
    require(result == SQLITE_OK, "tamper fixture: " + detail);
}
void test_restart_identity_state_and_history() {
    TempDir temp; const auto path = temp.path() / "state" / "cognitive.sqlite3";
    std::string id;
    {
        auto store = sovereign::cognition::CognitiveStore::Open(path);
        id = store->identity().system_id; require(!id.empty(), "identity generated");
        require(store->identity().schema_version == 1, "identity version");
        require(store->state().revision == 0, "initial revision");
        const auto state = store->update_state(0, R"({"continuity":true,"uncertainty":[]})",
            "2026-12-25T20:00:00Z");
        require(state.revision == 1, "revision increments");
        require(store->events().front().event_class == sovereign::cognition::EventClass::StateTransition,
            "state update must have its own event classification");
        sovereign::cognition::EventInput event;
        event.event_class = sovereign::cognition::EventClass::Proposal;
        event.event_type = "proposal.created"; event.occurred_at = "2026-12-25T20:01:00Z";
        event.source_id = "test.inquiry"; event.trust_label = "local-test";
        event.provenance_json = R"({"source_commit":"52e9efeb"})";
        event.payload_json = R"({"proposal":"persistence test"})";
        store->append_event(event);
        require(store->events().size() == 2, "state and proposal history recorded");
        require(store->verify_integrity(), "chain valid before restart");
    }
    {
        auto store = sovereign::cognition::CognitiveStore::Open(path);
        require(store->identity().system_id == id, "identity stable after restart");
        require(store->state().revision == 1, "state persisted after restart");
        require(store->events().size() == 2, "event history persisted");
        require(store->verify_integrity(), "chain valid after restart");
    }
}
void test_invalid_input_and_revision_conflict() {
    TempDir temp; auto store = sovereign::cognition::CognitiveStore::Open(temp.path() / "state.db");
    require_throws([&] { (void)store->update_state(0, "{bad", "2026-12-25T20:00:00Z"); },
        "invalid JSON rejected");
    require_throws([&] { (void)store->update_state(9, R"({"x":1})", "2026-12-25T20:00:00Z"); },
        "stale revision rejected");
    require(store->state().revision == 0 && store->events().empty(), "rejected state updates are atomic");
    sovereign::cognition::EventInput event;
    event.event_type = "thought.invalid"; event.occurred_at = "2026-12-25T20:00:00Z";
    event.source_id = "test"; event.trust_label = "untrusted";
    event.provenance_json = "{bad"; event.payload_json = "{}";
    require_throws([&] { store->append_event(event); }, "invalid provenance rejected");
    require(store->events().empty(), "invalid event not journaled");
    event.provenance_json = "{}";
    event.event_type = "cognitive.state.updated";
    require_throws([&] { store->append_event(event); }, "internal state-transition event type must be reserved");
    require(store->events().empty(), "caller must not forge internal state history");
}
void test_corruption_fails_closed() {
    TempDir temp; const auto path = temp.path() / "state.db";
    {
        auto store = sovereign::cognition::CognitiveStore::Open(path);
        sovereign::cognition::EventInput event;
        event.event_type = "thought.seed"; event.occurred_at = "2026-12-25T20:00:00Z";
        event.source_id = "test"; event.trust_label = "local-test";
        event.provenance_json = R"({"fixture":true})"; event.payload_json = R"({"value":"original"})";
        store->append_event(event);
    }
    tamper(path);
    require_throws([&] { (void)sovereign::cognition::CognitiveStore::Open(path); },
        "tampered event must fail closed");
}
void execute_sql(const std::filesystem::path& path, const char* sql) {
    sqlite3* db = nullptr; const auto name = path.string();
    require(sqlite3_open(name.c_str(), &db) == SQLITE_OK, "open mutation fixture");
    char* error = nullptr; const int result = sqlite3_exec(db, sql, nullptr, nullptr, &error);
    const std::string detail = error ? error : ""; sqlite3_free(error); sqlite3_close(db);
    require(result == SQLITE_OK, "mutation fixture: " + detail);
}
void test_identity_and_state_tampering_fail_closed() {
    {
        TempDir temp; const auto path = temp.path() / "identity.db";
        { auto store = sovereign::cognition::CognitiveStore::Open(path); }
        execute_sql(path, "UPDATE system_identity SET system_id='00000000-0000-4000-8000-000000000000'");
        require_throws([&] { (void)sovereign::cognition::CognitiveStore::Open(path); },
            "identity modification must fail closed");
    }
    {
        TempDir temp; const auto path = temp.path() / "state.db";
        { auto store = sovereign::cognition::CognitiveStore::Open(path); }
        execute_sql(path, "UPDATE cognitive_state SET document_json='{\"forged\":true}'");
        require_throws([&] { (void)sovereign::cognition::CognitiveStore::Open(path); },
            "cognitive state modification must fail closed");
    }
}
void test_unsupported_schema_fails_closed() {
    TempDir temp; const auto path = temp.path() / "schema.db";
    { auto store = sovereign::cognition::CognitiveStore::Open(path); }
    execute_sql(path, "PRAGMA user_version=99");
    require_throws([&] { (void)sovereign::cognition::CognitiveStore::Open(path); },
        "unsupported schema must not be reset or migrated implicitly");
}
void test_unversioned_foreign_database_fails_closed() {
    TempDir temp; const auto path = temp.path() / "foreign.db";
    execute_sql(path, "PRAGMA application_id=12345");
    require_throws([&] { (void)sovereign::cognition::CognitiveStore::Open(path); },
        "unversioned database owned by another application must not be initialized");
}
void test_state_and_event_transaction_rolls_back_together() {
    TempDir temp; const auto path = temp.path() / "atomic.db";
    {
        auto store = sovereign::cognition::CognitiveStore::Open(path);
        execute_sql(path, "CREATE TRIGGER reject_event BEFORE INSERT ON event_journal "
            "BEGIN SELECT RAISE(ABORT,'injected journal failure'); END");
        require_throws([&] {
            (void)store->update_state(0, R"({"must":"rollback"})", "2026-12-25T20:00:00Z");
        }, "injected journal failure must abort state update");
        require(store->state().revision == 0 && store->state().document_json == "{}",
            "state row must roll back when journal append fails");
        require(store->events().empty(), "failed transaction must leave no event");
    }
}
int process_write(const std::filesystem::path& database, const std::filesystem::path& marker) {
    std::filesystem::remove(database);
    auto store = sovereign::cognition::CognitiveStore::Open(database);
    const auto identity = store->identity();
    (void)store->update_state(0, R"({"process_restart":{"written":true}})", "2026-12-25T20:00:00Z");
    sovereign::cognition::EventInput event;
    event.event_class = sovereign::cognition::EventClass::Proposal;
    event.event_type = "proposal.process_restart"; event.occurred_at = "2026-12-25T20:01:00Z";
    event.source_id = "process-writer"; event.trust_label = "test";
    event.provenance_json = R"({"phase":"writer"})"; event.payload_json = R"({"persisted":true})";
    store->append_event(event);
    std::ofstream output(marker); output << identity.system_id;
    require(output.good(), "write process identity marker");
    return 0;
}
int process_read(const std::filesystem::path& database, const std::filesystem::path& marker) {
    std::ifstream input(marker); std::string expected_id; input >> expected_id;
    require(!expected_id.empty(), "read process identity marker");
    auto store = sovereign::cognition::CognitiveStore::Open(database);
    require(store->identity().system_id == expected_id, "identity must survive separate process");
    require(store->state().revision == 1, "state must survive separate process");
    require(store->state().document_json == R"({"process_restart":{"written":true}})",
        "state document must survive separate process");
    require(store->events().size() == 2, "journal must survive separate process");
    require(store->verify_integrity(), "reopened process must verify the complete chain");
    return 0;
}
void test_event_page_is_bounded_and_returns_latest() {
    TempDir temp; auto store = sovereign::cognition::CognitiveStore::Open(temp.path() / "pages.db");
    for (int index = 1; index <= 3; ++index) {
        sovereign::cognition::EventInput event;
        event.event_type = "thought.page_test";
        event.occurred_at = "2026-12-25T20:00:0" + std::to_string(index) + "Z";
        event.source_id = "test"; event.trust_label = "local-test";
        event.provenance_json = "{}"; event.payload_json = "{\"index\":" + std::to_string(index) + "}";
        store->append_event(event);
    }
    const auto page = store->events(2);
    require(page.size() == 2 && page[0].sequence == 2 && page[1].sequence == 3,
        "bounded event page must return the latest records in ascending order");
    require_throws([&] { (void)store->events(0); }, "zero-sized event page must be rejected");
}
void test_utf8_database_path() {
    TempDir temp;
    const auto path = temp.path() / std::filesystem::path(u8"sovereign-Δ.db");
    auto store = sovereign::cognition::CognitiveStore::Open(path);
    require(store->verify_integrity(), "UTF-8 database path must open and verify");
}
void test_database_symlink_refused() {
#if defined(__unix__) || defined(__APPLE__)
    TempDir temp; const auto target = temp.path() / "target.db";
    { auto store = sovereign::cognition::CognitiveStore::Open(target); }
    const auto link = temp.path() / "linked.db";
    std::filesystem::create_symlink(target, link);
    require_throws([&] { (void)sovereign::cognition::CognitiveStore::Open(link); },
        "database symlink target must be rejected");
#endif
}
void test_missing_append_only_guard_fails_closed() {
    TempDir temp; const auto path = temp.path() / "missing-trigger.db";
    { auto store = sovereign::cognition::CognitiveStore::Open(path); }
    execute_sql(path, "DROP TRIGGER event_journal_no_delete");
    require_throws([&] { (void)sovereign::cognition::CognitiveStore::Open(path); },
        "missing append-only trigger must fail closed");
}
void test_event_journal_rejects_ordinary_mutation() {
    TempDir temp; const auto path = temp.path() / "append-only.db";
    {
        auto store = sovereign::cognition::CognitiveStore::Open(path);
        sovereign::cognition::EventInput event;
        event.event_type = "thought.append_only"; event.occurred_at = "2026-12-25T20:00:00Z";
        event.source_id = "test"; event.trust_label = "local-test";
        event.provenance_json = "{}"; event.payload_json = "{}";
        store->append_event(event);
    }
    sqlite3* db = nullptr; const auto filename = path.string();
    require(sqlite3_open(filename.c_str(), &db) == SQLITE_OK, "open append-only fixture");
    char* error = nullptr;
    const int update_result = sqlite3_exec(db, "UPDATE event_journal SET payload_json='{}' WHERE sequence=1",
        nullptr, nullptr, &error);
    sqlite3_free(error); error = nullptr;
    const int delete_result = sqlite3_exec(db, "DELETE FROM event_journal WHERE sequence=1",
        nullptr, nullptr, &error);
    sqlite3_free(error); sqlite3_close(db);
    require(update_result == SQLITE_CONSTRAINT, "ordinary event update must be blocked by trigger");
    require(delete_result == SQLITE_CONSTRAINT, "ordinary event deletion must be blocked by trigger");
}
void test_authorization_record_is_only_evidence() {
    TempDir temp; auto store = sovereign::cognition::CognitiveStore::Open(temp.path() / "state.db");
    sovereign::cognition::EventInput record;
    record.event_class = sovereign::cognition::EventClass::AuthorizationRecord;
    record.event_type = "authorization.decision.recorded";
    record.occurred_at = "2026-12-25T20:00:00Z"; record.source_id = "test.governance";
    record.trust_label = "record-only"; record.provenance_json = R"({"decision_source":"test"})";
    record.payload_json = R"({"decision":"denied","scope":"test-only"})";
    store->append_event(record);
    require(store->events().front().event_class == sovereign::cognition::EventClass::AuthorizationRecord,
        "authorization decision is a record classification, not a grant");
}
}
int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string(argv[1]) == "--process-write")
            return process_write(argv[2], argv[3]);
        if (argc == 4 && std::string(argv[1]) == "--process-read")
            return process_read(argv[2], argv[3]);
        test_restart_identity_state_and_history();
        test_invalid_input_and_revision_conflict();
        test_corruption_fails_closed();
        test_identity_and_state_tampering_fail_closed();
        test_unsupported_schema_fails_closed();
        test_unversioned_foreign_database_fails_closed();
        test_state_and_event_transaction_rolls_back_together();
        test_event_page_is_bounded_and_returns_latest();
        test_utf8_database_path();
        test_database_symlink_refused();
        test_missing_append_only_guard_fails_closed();
        test_event_journal_rejects_ordinary_mutation();
        test_authorization_record_is_only_evidence();
        std::cout << "PASS: identity, persistence, provenance, integrity, fail-closed, boundary tests\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n'; return 1;
    }
}
