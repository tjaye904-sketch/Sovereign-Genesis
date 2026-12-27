#include "sovereign/events/ledger.hpp"

#include <cassert>
#include <iostream>
#include <string>

using namespace sovereign::events;

static int failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::cerr << "FAIL: " << #cond << " at " << __FILE__ << ":" << __LINE__ << "\n"; \
        ++failures; \
    } \
} while (0)

static RequestDigest make_digest(char c = 'a') {
    return RequestDigest{std::string(64, c)};
}

static void test_idempotency_same_key_same_digest() {
    TaskLedger ledger;
    auto r1 = ledger.create_or_get_task(
        TaskId{"task-1"}, IdempotencyKey{"key-1"}, make_digest('a'),
        CorrelationId{"corr-1"}, 1000, 5000);
    CHECK(r1);
    CHECK(r1.value.state == TaskState::Proposed);

    auto r2 = ledger.create_or_get_task(
        TaskId{"task-1b"}, IdempotencyKey{"key-1"}, make_digest('a'),
        CorrelationId{"corr-1"}, 1000, 5000);
    CHECK(r2);
    CHECK(r2.value.id.value == "task-1");          // returned existing
    CHECK(ledger.task_count() == 1);
}

static void test_idempotency_conflict() {
    TaskLedger ledger;
    auto r1 = ledger.create_or_get_task(
        TaskId{"task-1"}, IdempotencyKey{"key-1"}, make_digest('a'),
        CorrelationId{"corr-1"}, 1000);
    CHECK(r1);

    auto r2 = ledger.create_or_get_task(
        TaskId{"task-2"}, IdempotencyKey{"key-1"}, make_digest('b'),
        CorrelationId{"corr-1"}, 1000);
    CHECK(!r2);
    CHECK(r2.error == DomainError::IdempotencyConflict);
    CHECK(ledger.task_count() == 1);
}

static void test_happy_path_to_ready() {
    TaskLedger ledger;
    auto created = ledger.create_or_get_task(
        TaskId{"t1"}, IdempotencyKey{"k1"}, make_digest(),
        CorrelationId{"c1"}, 1000, 9000);
    CHECK(created);

    auto t1 = ledger.transition(TaskId{"t1"}, TaskState::AwaitingAuthorization,
                                "need auth", 1100);
    CHECK(t1);
    CHECK(t1.value.state == TaskState::AwaitingAuthorization);

    auto t2 = ledger.transition(TaskId{"t1"}, TaskState::Authorized,
                                "auth granted", 1200,
                                "auth-ref-001", "policy-v1");
    CHECK(t2);
    CHECK(t2.value.state == TaskState::Authorized);
    CHECK(t2.value.authorization_ref == "auth-ref-001");

    // Pre-action audit must be recorded before Ready
    auto bad = ledger.transition(TaskId{"t1"}, TaskState::Ready,
                                 "try ready without audit", 1300);
    CHECK(!bad);
    CHECK(bad.error == DomainError::MissingPreActionAudit);

    auto t3 = ledger.transition(TaskId{"t1"}, TaskState::Ready,
                                "ready after audit", 1400,
                                {}, {}, AuditStatus::Recorded);
    CHECK(t3);
    CHECK(t3.value.state == TaskState::Ready);
    CHECK(t3.value.pre_action_audit == AuditStatus::Recorded);
}

static void test_forbidden_transitions() {
    TaskLedger ledger;
    ledger.create_or_get_task(TaskId{"t1"}, IdempotencyKey{"k1"}, make_digest(),
                              CorrelationId{"c1"}, 1000);

    // Cannot jump Proposed -> Running
    auto bad = ledger.transition(TaskId{"t1"}, TaskState::Running, "illegal", 1100);
    CHECK(!bad);
    CHECK(bad.error == DomainError::InvalidTransition);
}

static void test_deadline_before_running() {
    TaskLedger ledger;
    ledger.create_or_get_task(TaskId{"t1"}, IdempotencyKey{"k1"}, make_digest(),
                              CorrelationId{"c1"}, 1000, 1500); // deadline 1500

    ledger.transition(TaskId{"t1"}, TaskState::AwaitingAuthorization, "a", 1100);
    ledger.transition(TaskId{"t1"}, TaskState::Authorized, "b", 1200,
                      "auth-ref", "pv1");
    ledger.transition(TaskId{"t1"}, TaskState::Ready, "c", 1300,
                      {}, {}, AuditStatus::Recorded);

    // now past deadline
    auto expired = ledger.transition(TaskId{"t1"}, TaskState::Running, "late", 1600);
    CHECK(!expired);
    CHECK(expired.error == DomainError::DeadlineExceeded);

    // Explicit expire is allowed
    auto exp = ledger.transition(TaskId{"t1"}, TaskState::Expired, "deadline", 1600);
    CHECK(exp);
    CHECK(exp.value.state == TaskState::Expired);
}

static void test_no_cancel_after_running() {
    TaskLedger ledger;
    ledger.create_or_get_task(TaskId{"t1"}, IdempotencyKey{"k1"}, make_digest(),
                              CorrelationId{"c1"}, 1000, 0);
    ledger.transition(TaskId{"t1"}, TaskState::AwaitingAuthorization, "a", 1100);
    ledger.transition(TaskId{"t1"}, TaskState::Authorized, "b", 1200, "ref", "pv");
    ledger.transition(TaskId{"t1"}, TaskState::Ready, "c", 1300, {}, {}, AuditStatus::Recorded);
    ledger.transition(TaskId{"t1"}, TaskState::Running, "start", 1400);

    auto bad = ledger.transition(TaskId{"t1"}, TaskState::Cancelled, "too late", 1500);
    CHECK(!bad);
    CHECK(bad.error == DomainError::CancellationAfterSideEffect);
}

static void test_outcome_unknown_and_reconcile() {
    TaskLedger ledger;
    ledger.create_or_get_task(TaskId{"t1"}, IdempotencyKey{"k1"}, make_digest(),
                              CorrelationId{"c1"}, 1000);
    ledger.transition(TaskId{"t1"}, TaskState::AwaitingAuthorization, "a", 1100);
    ledger.transition(TaskId{"t1"}, TaskState::Authorized, "b", 1200, "ref", "pv");
    ledger.transition(TaskId{"t1"}, TaskState::Ready, "c", 1300, {}, {}, AuditStatus::Recorded);
    ledger.transition(TaskId{"t1"}, TaskState::Running, "go", 1400);

    auto unk = ledger.transition(TaskId{"t1"}, TaskState::OutcomeUnknown,
                                 "effect may have occurred", 1500);
    CHECK(unk);
    CHECK(unk.value.state == TaskState::OutcomeUnknown);

    // Cannot go to Succeeded from OutcomeUnknown
    auto bad = ledger.transition(TaskId{"t1"}, TaskState::Succeeded, "no", 1600);
    CHECK(!bad);

    auto pend = ledger.transition(TaskId{"t1"}, TaskState::ReconciliationPending,
                                  "start reconcile", 1700);
    CHECK(pend);

    auto done = ledger.transition(TaskId{"t1"}, TaskState::Reconciled,
                                  "resolved", 1800,
                                  {}, {}, AuditStatus::Pending, AuditStatus::Recorded,
                                  OutcomeKind::Succeeded, "ok after reconcile");
    CHECK(done);
    CHECK(done.value.state == TaskState::Reconciled);
}

static void test_event_recording() {
    TaskLedger ledger;
    EventEnvelope ev;
    ev.id = EventId{"ev-1"};
    ev.correlation = CorrelationId{"corr-1"};
    ev.kind = EventKind::Thought;
    ev.occurred_at = 1000;
    ev.actor_source = "cognition";
    ev.thought.content = "internal thought";

    auto r = ledger.record_event(ev);
    CHECK(r);
    CHECK(ledger.event_count() == 1);

    // Duplicate ID rejected
    auto dup = ledger.record_event(ev);
    CHECK(!dup);
    CHECK(dup.error == DomainError::DuplicateEventId);
}

static void test_invalid_digest() {
    TaskLedger ledger;
    RequestDigest bad{"ABCDEF"}; // too short + uppercase
    auto r = ledger.create_or_get_task(
        TaskId{"t1"}, IdempotencyKey{"k1"}, bad,
        CorrelationId{"c1"}, 1000);
    CHECK(!r);
    CHECK(r.error == DomainError::InvalidInput);
}

int main() {
    test_idempotency_same_key_same_digest();
    test_idempotency_conflict();
    test_happy_path_to_ready();
    test_forbidden_transitions();
    test_deadline_before_running();
    test_no_cancel_after_running();
    test_outcome_unknown_and_reconcile();
    test_event_recording();
    test_invalid_digest();

    if (failures == 0) {
        std::cout << "PASS: all event/task lifecycle domain tests\n";
        return 0;
    }
    std::cerr << "FAILED: " << failures << " assertion(s)\n";
    return 1;
}
