#include "sovereign/events.hpp"

#include <algorithm>
#include <cctype>
#include <utility>
#include <type_traits>

namespace sovereign::events {
namespace {
constexpr std::size_t kMaxIdentifier = 128U;
constexpr std::size_t kMaxText = 4'096U;
constexpr std::size_t kMaxPayload = 65'536U;
constexpr std::size_t kMaxEvents = 100'000U;
constexpr std::size_t kMaxTasks = 50'000U;
constexpr std::size_t kMaxHistory = 10'000U;

ValidationResult fail(LifecycleError error, std::string message) {
    return {error, std::move(message)};
}
bool bounded(const std::string& value, std::size_t maximum = kMaxIdentifier) {
    return !value.empty() && value.size() <= maximum;
}
bool valid_hex_digest(const std::string& value) {
    return value.size() == 64U && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
bool valid_kind(EventKind value) { return value >= EventKind::Thought && value <= EventKind::Audit; }
bool valid_audit(AuditStatus value) { return value >= AuditStatus::NotRecorded && value <= AuditStatus::Failed; }
bool valid_outcome(OutcomeKind value) { return value >= OutcomeKind::None && value <= OutcomeKind::Unknown; }
bool payload_matches(EventKind kind, const EventPayload& payload) {
    switch (kind) {
    case EventKind::Thought: return std::holds_alternative<ThoughtPayload>(payload);
    case EventKind::Proposal: return std::holds_alternative<ProposalPayload>(payload);
    case EventKind::AuthorizationEvidence: return std::holds_alternative<AuthorizationPayload>(payload);
    case EventKind::TaskTransition: return std::holds_alternative<TaskTransitionPayload>(payload);
    case EventKind::Outcome: return std::holds_alternative<OutcomePayload>(payload);
    case EventKind::Audit: return std::holds_alternative<AuditPayload>(payload);
    }
    return false;
}
bool task_event(EventKind kind) {
    return kind == EventKind::TaskTransition || kind == EventKind::Outcome || kind == EventKind::Audit;
}
std::size_t payload_size(const EventEnvelope& event) {
    std::size_t size = 0U;
    std::visit([&size](const auto& payload) {
        using T = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<T, ThoughtPayload>) size = payload.content.size();
        else if constexpr (std::is_same_v<T, ProposalPayload>) size = payload.request_reference.size() + payload.request_digest.value.size();
        else if constexpr (std::is_same_v<T, AuthorizationPayload>) size = payload.decision_reference.size() + payload.policy_version.size();
        else if constexpr (std::is_same_v<T, TaskTransitionPayload>) size = payload.from_state.size() + payload.to_state.size() + payload.reason.size();
        else if constexpr (std::is_same_v<T, OutcomePayload>) size = payload.observation_reference.size();
        else if constexpr (std::is_same_v<T, AuditPayload>) size = payload.audit_reference.size();
    }, event.payload);
    for (const auto& [key, value] : event.provenance) size += key.size() + value.size();
    return size;
}
bool allowed(TaskState from, TaskState to) {
    switch (from) {
    case TaskState::Proposed:
        return to == TaskState::AwaitingAuthorization || to == TaskState::Rejected || to == TaskState::Cancelled || to == TaskState::Expired;
    case TaskState::AwaitingAuthorization:
        return to == TaskState::Authorized || to == TaskState::Rejected || to == TaskState::Cancelled || to == TaskState::Expired;
    case TaskState::Authorized:
        return to == TaskState::Ready || to == TaskState::Rejected || to == TaskState::Cancelled || to == TaskState::Expired;
    case TaskState::Ready:
        return to == TaskState::Running || to == TaskState::Cancelled || to == TaskState::Expired;
    case TaskState::Running:
        return to == TaskState::Succeeded || to == TaskState::Failed || to == TaskState::OutcomeUnknown || to == TaskState::ReconciliationPending;
    case TaskState::OutcomeUnknown: return to == TaskState::ReconciliationPending;
    case TaskState::ReconciliationPending: return to == TaskState::Reconciled;
    case TaskState::Succeeded: case TaskState::Failed: case TaskState::Rejected:
    case TaskState::Cancelled: case TaskState::Expired: case TaskState::Reconciled: return false;
    }
    return false;
}
TaskResult task_fail(LifecycleError error, std::string message) {
    return {error, std::move(message), std::nullopt, false};
}
} // namespace

ValidationResult validate_event(const EventEnvelope& event) {
    if (!bounded(event.id.value) || !bounded(event.correlation_id.value) ||
        !bounded(event.actor.value) || !bounded(event.source.value))
        return fail(LifecycleError::InvalidIdentifier, "event identity, actor, and source must be nonempty and bounded");
    if (event.causation_id && (!bounded(event.causation_id->value) || event.causation_id->value == event.id.value))
        return fail(LifecycleError::InvalidCausation, "causation must be bounded and cannot reference the event itself");
    if (event.task_id && !bounded(event.task_id->value))
        return fail(LifecycleError::InvalidIdentifier, "task identifier must be nonempty and bounded");
    if (event.schema_major != 1U)
        return fail(LifecycleError::UnsupportedSchema, "unsupported event schema major version");
    if (!valid_kind(event.kind) || !payload_matches(event.kind, event.payload))
        return fail(LifecycleError::PayloadMismatch, "event kind does not match its typed payload");
    if (event.correlation_id.value.empty()) return fail(LifecycleError::MissingCorrelation, "correlation identifier is required");
    if (task_event(event.kind) && !event.task_id)
        return fail(LifecycleError::MissingTaskId, "task lifecycle events require a task identifier");
    if (event.occurred_at < 0) return fail(LifecycleError::InvalidTimestamp, "occurred-at timestamp cannot be negative");
    if (event.provenance.size() > 32U) return fail(LifecycleError::PayloadTooLarge, "provenance entry count exceeds limit");
    for (const auto& [key, value] : event.provenance) {
        if (!bounded(key, 128U) || value.size() > 1'024U)
            return fail(LifecycleError::InvalidEvent, "provenance keys and values must be bounded");
    }
    if (payload_size(event) > kMaxPayload) return fail(LifecycleError::PayloadTooLarge, "event payload exceeds 65536 bytes");
    bool payload_valid = std::visit([](const auto& payload) {
        using T = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<T, ThoughtPayload>) return payload.content.size() <= kMaxPayload;
        else if constexpr (std::is_same_v<T, ProposalPayload>) return bounded(payload.request_reference, kMaxText) && valid_hex_digest(payload.request_digest.value);
        else if constexpr (std::is_same_v<T, AuthorizationPayload>) return bounded(payload.decision_reference, kMaxText) && bounded(payload.policy_version, 256U);
        else if constexpr (std::is_same_v<T, TaskTransitionPayload>) return bounded(payload.from_state, 64U) && bounded(payload.to_state, 64U) && bounded(payload.reason, kMaxText) && payload.sequence > 0U;
        else if constexpr (std::is_same_v<T, OutcomePayload>) return valid_outcome(payload.outcome) && payload.outcome != OutcomeKind::None && bounded(payload.observation_reference, kMaxText);
        else if constexpr (std::is_same_v<T, AuditPayload>) return payload.phase >= AuditPhase::PreAction && payload.phase <= AuditPhase::PostAction && valid_audit(payload.status) && bounded(payload.audit_reference, kMaxText);
        return false;
    }, event.payload);
    if (!payload_valid) return fail(LifecycleError::InvalidEvent, "typed event payload failed validation");
    return {};
}

ValidationResult EventLedger::append(EventEnvelope event) {
    const auto validation = validate_event(event);
    if (!validation.ok()) return validation;
    std::lock_guard lock(mutex_);
    if (events_.size() >= kMaxEvents) return fail(LifecycleError::CapacityExceeded, "event ledger capacity reached");
    if (index_.contains(event.id.value)) return fail(LifecycleError::DuplicateEventId, "event identifier already exists");
    if (event.causation_id && !index_.contains(event.causation_id->value))
        return fail(LifecycleError::InvalidCausation, "causation must reference an event already present in this process-local ledger");
    index_.emplace(event.id.value, events_.size());
    events_.push_back(std::move(event));
    return {};
}
std::optional<EventEnvelope> EventLedger::find(const EventId& id) const {
    std::lock_guard lock(mutex_);
    const auto found = index_.find(id.value);
    if (found == index_.end()) return std::nullopt;
    return events_[found->second];
}
std::vector<EventEnvelope> EventLedger::events() const { std::lock_guard lock(mutex_); return events_; }
std::size_t EventLedger::size() const noexcept { std::lock_guard lock(mutex_); return events_.size(); }

TaskResult TaskLedger::create(const TaskRequest& request) {
    if (!bounded(request.id.value) || !bounded(request.idempotency_key.value) ||
        !bounded(request.correlation_id.value) || !valid_hex_digest(request.request_digest.value) ||
        request.created_at < 0 || request.deadline <= request.created_at)
        return task_fail(LifecycleError::InvalidRequest, "task identifiers, SHA-256 digest, and deadline must be valid");
    std::lock_guard lock(mutex_);
    const auto key = request.idempotency_key.value;
    const auto existing_key = idempotency_index_.find(key);
    if (existing_key != idempotency_index_.end()) {
        const auto& existing = tasks_.at(existing_key->second);
        if (existing.request_digest != request.request_digest)
            return task_fail(LifecycleError::IdempotencyConflict, "idempotency key is already bound to a different request digest");
        return {LifecycleError::None, {}, existing, false};
    }
    if (tasks_.size() >= kMaxTasks) return task_fail(LifecycleError::CapacityExceeded, "task ledger capacity reached");
    if (tasks_.contains(request.id.value)) return task_fail(LifecycleError::DuplicateTaskId, "task identifier already exists");
    TaskRecord task;
    task.id = request.id; task.idempotency_key = request.idempotency_key; task.request_digest = request.request_digest;
    task.correlation_id = request.correlation_id; task.created_at = request.created_at; task.deadline = request.deadline;
    task.history.push_back({TaskState::Proposed, TaskState::Proposed, "task_created", request.created_at, 1U});
    idempotency_index_.emplace(key, request.id.value);
    tasks_.emplace(request.id.value, task);
    return {LifecycleError::None, {}, std::move(task), true};
}

TaskResult TaskLedger::transition(const TaskId& id, const TaskTransition& change) {
    if (!bounded(id.value) || !bounded(change.reason, kMaxText) || change.occurred_at < 0 ||
        !valid_audit(change.pre_action_audit) || !valid_audit(change.post_action_audit) || !valid_outcome(change.outcome))
        return task_fail(LifecycleError::InvalidRequest, "transition identity, reason, time, or enum is invalid");
    std::lock_guard lock(mutex_);
    auto found = tasks_.find(id.value);
    if (found == tasks_.end()) return task_fail(LifecycleError::MissingTask, "task does not exist");
    auto& stored_task = found->second;
    TaskRecord task = stored_task;
    if (change.occurred_at < task.history.back().occurred_at)
        return task_fail(LifecycleError::InvalidRequest, "transition timestamps must be monotonic");
    if (!allowed(task.state, change.next)) return task_fail(LifecycleError::InvalidTransition, "transition is not allowed from current task state");
    if (task.history.size() >= kMaxHistory) return task_fail(LifecycleError::CapacityExceeded, "task transition history capacity reached");
    const bool before_boundary = task.state != TaskState::Running && task.state != TaskState::OutcomeUnknown && task.state != TaskState::ReconciliationPending;
    if (before_boundary && change.occurred_at >= task.deadline && change.next != TaskState::Expired)
        return task_fail(LifecycleError::DeadlineExpired, "task deadline has elapsed before the side-effect boundary");
    if (change.next == TaskState::Expired && (!before_boundary || change.occurred_at < task.deadline))
        return task_fail(LifecycleError::InvalidTransition, "expiry is only valid at or after deadline and before Running");
    if (change.next == TaskState::Authorized) {
        if (!bounded(change.authorization_reference, kMaxText) || !bounded(change.policy_version, 256U))
            return task_fail(LifecycleError::InvalidAuthorization, "authorization reference and policy version are required; neither is verified here");
        task.authorization_reference = change.authorization_reference;
        task.policy_version = change.policy_version;
    }
    if (change.next == TaskState::Ready) {
        if (!bounded(task.authorization_reference, kMaxText) || !bounded(task.policy_version, 256U))
            return task_fail(LifecycleError::InvalidAuthorization, "Ready requires descriptive authorization and policy references");
        if (change.pre_action_audit != AuditStatus::Recorded)
            return task_fail(LifecycleError::AuditRequired, "Ready requires recorded pre-action audit status");
        task.pre_action_audit = change.pre_action_audit;
    }
    if (change.next == TaskState::Running && task.pre_action_audit != AuditStatus::Recorded)
        return task_fail(LifecycleError::AuditRequired, "Running requires pre-action audit status Recorded");
    if (change.next == TaskState::Succeeded || change.next == TaskState::Failed) {
        const auto expected = change.next == TaskState::Succeeded ? OutcomeKind::Succeeded : OutcomeKind::Failed;
        if (change.outcome != expected || !bounded(change.outcome_reference, kMaxText))
            return task_fail(LifecycleError::InvalidOutcome, "terminal outcome must match the observed success/failure and include a reference");
        if (change.post_action_audit != AuditStatus::Recorded)
            return task_fail(LifecycleError::AuditRequired, "terminal outcome requires recorded post-action audit");
        task.outcome = change.outcome; task.outcome_reference = change.outcome_reference;
        task.post_action_audit = change.post_action_audit;
    }
    if (change.next == TaskState::OutcomeUnknown) {
        if (change.outcome != OutcomeKind::Unknown)
            return task_fail(LifecycleError::InvalidOutcome, "OutcomeUnknown requires an explicitly unknown observed result");
        task.outcome = OutcomeKind::Unknown;
    }
    if (change.next == TaskState::ReconciliationPending) {
        if (task.state == TaskState::Running) {
            if (change.outcome == OutcomeKind::Unknown) task.outcome = OutcomeKind::Unknown;
            else if ((change.outcome == OutcomeKind::Succeeded || change.outcome == OutcomeKind::Failed || change.outcome == OutcomeKind::NoEffect) &&
                bounded(change.outcome_reference, kMaxText)) {
                task.outcome = change.outcome; task.outcome_reference = change.outcome_reference;
            } else return task_fail(LifecycleError::InvalidOutcome, "reconciliation requires a known outcome reference or explicit unknown outcome");
            if (task.outcome != OutcomeKind::Unknown && change.post_action_audit != AuditStatus::Failed)
                return task_fail(LifecycleError::AuditRequired, "known outcome enters reconciliation only when post-action audit failed");
        }
        if (task.state == TaskState::OutcomeUnknown && task.outcome != OutcomeKind::Unknown)
            return task_fail(LifecycleError::InvalidOutcome, "unknown outcome state was not established");
        task.post_action_audit = change.post_action_audit;
    }
    if (change.next == TaskState::Reconciled) {
        const bool resolved_outcome = change.outcome == OutcomeKind::Succeeded ||
            change.outcome == OutcomeKind::Failed || change.outcome == OutcomeKind::NoEffect;
        if (!bounded(change.reconciliation_reference, kMaxText) || change.post_action_audit != AuditStatus::Recorded ||
            !resolved_outcome || !bounded(change.outcome_reference, kMaxText))
            return task_fail(LifecycleError::ReconciliationRequired, "reconciliation requires a resolved outcome, outcome reference, resolution reference, and recorded post-action audit");
        task.outcome = change.outcome;
        task.outcome_reference = change.outcome_reference;
        task.reconciliation_reference = change.reconciliation_reference;
        task.post_action_audit = change.post_action_audit;
    }
    if (change.next == TaskState::Cancelled && !before_boundary)
        return task_fail(LifecycleError::InvalidTransition, "cancellation after Running cannot promise absence of side effects");
    const auto prior = task.state;
    task.state = change.next;
    task.history.push_back({prior, change.next, change.reason, change.occurred_at,
        static_cast<std::uint64_t>(task.history.size()) + 1U});
    stored_task = task;
    return {LifecycleError::None, {}, std::move(task), false};
}
std::optional<TaskRecord> TaskLedger::find(const TaskId& id) const {
    std::lock_guard lock(mutex_);
    const auto found = tasks_.find(id.value);
    if (found == tasks_.end()) return std::nullopt;
    return found->second;
}
std::size_t TaskLedger::size() const noexcept { std::lock_guard lock(mutex_); return tasks_.size(); }

const char* to_string(LifecycleError error) noexcept {
    switch (error) {
    case LifecycleError::None: return "none"; case LifecycleError::InvalidIdentifier: return "invalid_identifier";
    case LifecycleError::InvalidEvent: return "invalid_event"; case LifecycleError::UnsupportedSchema: return "unsupported_schema";
    case LifecycleError::PayloadMismatch: return "payload_mismatch"; case LifecycleError::MissingCorrelation: return "missing_correlation";
    case LifecycleError::MissingTaskId: return "missing_task_id"; case LifecycleError::InvalidCausation: return "invalid_causation";
    case LifecycleError::InvalidTimestamp: return "invalid_timestamp"; case LifecycleError::PayloadTooLarge: return "payload_too_large";
    case LifecycleError::DuplicateEventId: return "duplicate_event_id"; case LifecycleError::InvalidRequest: return "invalid_request";
    case LifecycleError::DuplicateTaskId: return "duplicate_task_id"; case LifecycleError::IdempotencyConflict: return "idempotency_conflict";
    case LifecycleError::MissingTask: return "missing_task"; case LifecycleError::InvalidTransition: return "invalid_transition";
    case LifecycleError::InvalidAuthorization: return "invalid_authorization"; case LifecycleError::AuditRequired: return "audit_required";
    case LifecycleError::DeadlineExpired: return "deadline_expired"; case LifecycleError::InvalidOutcome: return "invalid_outcome";
    case LifecycleError::ReconciliationRequired: return "reconciliation_required"; case LifecycleError::CapacityExceeded: return "capacity_exceeded";
    }
    return "unknown";
}
const char* to_string(TaskState state) noexcept {
    switch (state) {
    case TaskState::Proposed: return "proposed"; case TaskState::AwaitingAuthorization: return "awaiting_authorization";
    case TaskState::Authorized: return "authorized"; case TaskState::Ready: return "ready"; case TaskState::Running: return "running";
    case TaskState::Succeeded: return "succeeded"; case TaskState::Failed: return "failed"; case TaskState::Rejected: return "rejected";
    case TaskState::Cancelled: return "cancelled"; case TaskState::Expired: return "expired"; case TaskState::OutcomeUnknown: return "outcome_unknown";
    case TaskState::ReconciliationPending: return "reconciliation_pending"; case TaskState::Reconciled: return "reconciled";
    }
    return "unknown";
}

} // namespace sovereign::events
