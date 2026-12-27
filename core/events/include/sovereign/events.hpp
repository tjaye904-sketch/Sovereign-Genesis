#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace sovereign::events {

using Timestamp = std::int64_t; // Unix milliseconds; injected by caller.

struct EventId { std::string value; friend bool operator==(const EventId&, const EventId&) = default; };
struct CorrelationId { std::string value; friend bool operator==(const CorrelationId&, const CorrelationId&) = default; };
struct CausationId { std::string value; friend bool operator==(const CausationId&, const CausationId&) = default; };
struct TaskId { std::string value; friend bool operator==(const TaskId&, const TaskId&) = default; };
struct ActorRef { std::string value; friend bool operator==(const ActorRef&, const ActorRef&) = default; };
struct SourceRef { std::string value; friend bool operator==(const SourceRef&, const SourceRef&) = default; };
struct IdempotencyKey { std::string value; friend bool operator==(const IdempotencyKey&, const IdempotencyKey&) = default; };
struct RequestDigest { std::string value; friend bool operator==(const RequestDigest&, const RequestDigest&) = default; };

enum class EventKind : std::uint8_t { Thought = 1, Proposal, AuthorizationEvidence, TaskTransition, Outcome, Audit };
enum class OutcomeKind : std::uint8_t { None = 0, Succeeded, Failed, NoEffect, Unknown };
enum class AuditPhase : std::uint8_t { PreAction = 1, PostAction };
enum class AuditStatus : std::uint8_t { NotRecorded = 0, Recorded, Failed };

struct ThoughtPayload { std::string content; };
struct ProposalPayload { std::string request_reference; RequestDigest request_digest; };
struct AuthorizationPayload { std::string decision_reference; std::string policy_version; };
struct TaskTransitionPayload { std::string from_state; std::string to_state; std::string reason; std::uint64_t sequence{0}; };
struct OutcomePayload { OutcomeKind outcome{OutcomeKind::None}; std::string observation_reference; };
struct AuditPayload { AuditPhase phase{AuditPhase::PreAction}; AuditStatus status{AuditStatus::NotRecorded}; std::string audit_reference; };
using EventPayload = std::variant<ThoughtPayload, ProposalPayload, AuthorizationPayload,
    TaskTransitionPayload, OutcomePayload, AuditPayload>;

struct EventEnvelope {
    EventId id;
    CorrelationId correlation_id;
    std::optional<CausationId> causation_id;
    std::optional<TaskId> task_id;
    EventKind kind{EventKind::Thought};
    std::uint16_t schema_major{1};
    std::uint16_t schema_minor{0};
    Timestamp occurred_at{0};
    ActorRef actor;
    SourceRef source;
    std::map<std::string, std::string> provenance;
    EventPayload payload{ThoughtPayload{}};
};

enum class TaskState : std::uint8_t {
    Proposed = 1, AwaitingAuthorization, Authorized, Ready, Running,
    Succeeded, Failed, Rejected, Cancelled, Expired, OutcomeUnknown,
    ReconciliationPending, Reconciled
};

enum class LifecycleError : std::uint8_t {
    None = 0, InvalidIdentifier, InvalidEvent, UnsupportedSchema, PayloadMismatch,
    MissingCorrelation, MissingTaskId, InvalidCausation, InvalidTimestamp,
    PayloadTooLarge, DuplicateEventId, InvalidRequest, DuplicateTaskId,
    IdempotencyConflict, MissingTask, InvalidTransition, InvalidAuthorization,
    AuditRequired, DeadlineExpired, InvalidOutcome, ReconciliationRequired,
    CapacityExceeded
};

struct ValidationResult {
    LifecycleError error{LifecycleError::None};
    std::string message;
    [[nodiscard]] bool ok() const noexcept { return error == LifecycleError::None; }
    explicit operator bool() const noexcept { return ok(); }
};

[[nodiscard]] ValidationResult validate_event(const EventEnvelope& event);
[[nodiscard]] const char* to_string(LifecycleError error) noexcept;
[[nodiscard]] const char* to_string(TaskState state) noexcept;

class EventLedger final {
public:
    [[nodiscard]] ValidationResult append(EventEnvelope event);
    [[nodiscard]] std::optional<EventEnvelope> find(const EventId& id) const;
    [[nodiscard]] std::vector<EventEnvelope> events() const;
    [[nodiscard]] std::size_t size() const noexcept;
private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::size_t> index_;
    std::vector<EventEnvelope> events_;
};

struct TaskRequest {
    TaskId id;
    IdempotencyKey idempotency_key;
    RequestDigest request_digest;
    CorrelationId correlation_id;
    Timestamp created_at{0};
    Timestamp deadline{0};
};

struct TaskTransition {
    TaskState next{TaskState::Proposed};
    std::string reason;
    Timestamp occurred_at{0};
    std::string authorization_reference;
    std::string policy_version;
    AuditStatus pre_action_audit{AuditStatus::NotRecorded};
    OutcomeKind outcome{OutcomeKind::None};
    std::string outcome_reference;
    AuditStatus post_action_audit{AuditStatus::NotRecorded};
    std::string reconciliation_reference;
};

struct TaskTransitionRecord {
    TaskState from{TaskState::Proposed};
    TaskState to{TaskState::Proposed};
    std::string reason;
    Timestamp occurred_at{0};
    std::uint64_t sequence{0};
};

struct TaskRecord {
    TaskId id;
    IdempotencyKey idempotency_key;
    RequestDigest request_digest;
    CorrelationId correlation_id;
    Timestamp created_at{0};
    Timestamp deadline{0};
    TaskState state{TaskState::Proposed};
    std::string authorization_reference;
    std::string policy_version;
    AuditStatus pre_action_audit{AuditStatus::NotRecorded};
    OutcomeKind outcome{OutcomeKind::None};
    std::string outcome_reference;
    AuditStatus post_action_audit{AuditStatus::NotRecorded};
    std::string reconciliation_reference;
    std::vector<TaskTransitionRecord> history;
};

struct TaskResult {
    LifecycleError error{LifecycleError::None};
    std::string message;
    std::optional<TaskRecord> task;
    bool created{false};
    [[nodiscard]] bool ok() const noexcept { return error == LifecycleError::None; }
};

class TaskLedger final {
public:
    [[nodiscard]] TaskResult create(const TaskRequest& request);
    [[nodiscard]] TaskResult transition(const TaskId& id, const TaskTransition& change);
    [[nodiscard]] std::optional<TaskRecord> find(const TaskId& id) const;
    [[nodiscard]] std::size_t size() const noexcept;
private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, TaskRecord> tasks_;
    std::unordered_map<std::string, std::string> idempotency_index_;
};

} // namespace sovereign::events
