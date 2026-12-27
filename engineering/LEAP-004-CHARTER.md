# LEAP-004 — G3 Event & Task Lifecycle Contracts

- **Status:** CHARTERED — implementation has not started
- **Baseline:** local `main` at `8a4a578432cfa6eb02b54d1cc2990d7b11d315de0e72116674edd200d5e8d778` after LEAP-004 charter commit
- **Active branch:** `leap/004-g3-event-task-lifecycle`
- **Platform:** Dell5560 / Fedora Linux 45
- **Resource posture:** CPU-first, bounded, C++23, no model/GPU/network dependency
- **Primary requirements:** ACT-001, REL-001; supporting GOV-001 and SUB-001
- **G2 test mapping:** CT-010, CT-015, CT-019, CT-020, CT-021, CT-022, CT-044, CT-045

## 1. Objective

Define a typed, deterministic event and task lifecycle that preserves the separation between internal thought, inert proposal, authorization evidence, task execution state, and observed outcome. The lifecycle must be replay-aware, idempotency-aware, deadline-aware, cancellation-aware, and fail closed when outcome or audit state is uncertain.

This Leap establishes the domain contract only. It does not create an action executor or enable external side effects.

## 2. Scope

### 004.1 — Existing event/task inventory

- Inspect `CognitiveStore` event classes, event schema, append-only behavior, event IDs/sequences/hash chain, state update transactions, and existing tests.
- Map G2 event/task contracts and CT-010/015/019/020/021/022/044/045 to current implementation gaps.
- Record what is durable, what is only process-local, and what is not implemented.

### 004.2 — Typed event envelope

Define a platform-neutral event envelope with:
- stable event ID and schema version;
- correlation ID, causation ID, and optional task ID;
- explicit event kind and typed event payload;
- actor/source reference and provenance metadata;
- occurred-at and recorded-at time semantics;
- bounded payload size and strict version/enum validation;
- no authority-bearing fields trusted merely because they appear in serialized input.

### 004.3 — Task state machine

Define a typed task record and explicit transition graph for proposal, authorization wait, authorized, ready, running, completed, failed, cancelled, expired, unknown outcome, and reconciliation states. Each transition has preconditions, reason, time, and immutable history.

### 004.4 — Idempotency, deadlines, cancellation, and uncertain outcomes

- Bind an idempotency key to a canonical request digest and task identity.
- Same key/same digest resolves to the existing task; same key/different digest is rejected.
- Do not claim exactly-once external execution. Define the limits of deduplication and replay.
- A task interrupted after a side effect may have begun becomes `OutcomeUnknown`; it is not blindly retried.
- Cancellation before the side-effect boundary is distinct from cancellation after it.
- Pre-action audit failure blocks protected execution; post-action audit failure produces unresolved state and blocks blind retry.

### 004.5 — CPU-first domain implementation

- Implement typed event/task state and validation in a separate C++23 library.
- Keep it process-local and side-effect-free in this Leap.
- Do not persist task payloads or connect an executor until durable idempotency, audit, and recovery semantics are specified.

### 004.6 — Tests, documentation, and local closure

- Add deterministic positive, negative, replay, conflict, concurrency, deadline, cancellation, and unknown-outcome tests.
- Map tests to the applicable G2 contract cases.
- Run Release `-Werror`, CTest, GCC `-fanalyzer`, repeatable failure-mode tests, and documentation traceability.
- Update records, commit locally, merge to `main`, and post-merge verify.

## 3. Explicit exclusions

- No action executor, shell/process launch, network mutation, device operation, purchase, message send, or other external side effect.
- No production identity, owner-session authentication, trusted approval UI, or cryptographic receipt verification.
- No automatic approval or policy bypass from task state or event serialization.
- No durable task/event persistence adapter until idempotency, audit, recovery, and replay semantics are designed and tested.
- No model integration, GPU, web/sensor ingestion, autonomous curiosity, or unbounded scheduler.
- No changes to `CognitiveStore` append-only protections or historical upstream source in this Leap.

## 4. Acceptance criteria

- [ ] Event envelopes have stable identity, schema version, correlation/causation, source/provenance, and strict bounds.
- [ ] Thought, proposal, authorization evidence, task state, and outcome remain distinct types.
- [ ] Serialized event/task input is untrusted until validated; it cannot mint authority.
- [ ] Task transitions are explicit, bounded, reasoned, and immutable in history.
- [ ] Invalid transitions, duplicate IDs, and malformed versions fail closed.
- [ ] Idempotency binds one key to one canonical request digest; mismatched reuse is rejected.
- [ ] The implementation does not claim exactly-once external side effects.
- [ ] Deadline and cancellation semantics are deterministic and tested.
- [ ] Interrupted post-boundary tasks become `OutcomeUnknown`; no blind retry path exists.
- [ ] Audit dependency behavior is explicit for pre-action and post-action failures.
- [ ] No executor or external side effect exists in this Leap.
- [ ] Relevant tests, Release `-Werror`, GCC `-fanalyzer`, documentation traceability, self-review, local merge, and post-merge verification pass.

## 5. Work parts

| Part | Deliverable | Evidence | Status |
|---|---|---|---|
| 004.1 | Existing event/task inventory | `engineering/LEAP-004-GAP-INVENTORY.md`; event append/query, tests, and CT mapping inspected | COMPLETE |
| 004.2 | Typed event envelope contracts | `architecture/G3-EVENT-TASK-CONTRACTS.md`; event kinds, payloads, correlation/causation, schema and bounds defined | COMPLETE |
| 004.3 | Task state machine | Contract sections 4–6 define states, allowed transitions, audit, deadline, cancellation, and unknown-outcome rules | COMPLETE |
| 004.4 | Idempotency/replay/audit ADRs | ADR-0006 process-local idempotency boundary; ADR-0007 audit and unknown-outcome semantics | COMPLETE |
| 004.5 | CPU-first event/task domain library | Compiled library and deterministic tests | PLANNED |
| 004.6 | Verification and local integration | Release build, CTest, analyzer, docs, local merge | PLANNED |

## 6. Dependencies and risks

- LEAP-001 G2 contracts, LEAP-002 logical governance core, and LEAP-003 memory/epistemic domain are locally integrated and tested.
- `CognitiveStore` currently appends typed event-class labels with generic JSON payloads. It does not enforce typed task transitions, idempotency keys, replay protection, task deadlines, or audit dependencies.
- The append-only event journal is useful for evidence but does not by itself provide durable idempotency or exactly-once execution.
- A task state of `Authorized` is descriptive until a future trusted executor revalidates a current receipt at the side-effect boundary.

## 7. Verification standard

Project-owned automated tests, objective checks, and documented self-review are sufficient for acceptance. Independent review is not required. Tests must accurately state their scope and must not imply that a domain state machine authorizes or performs an external action.
