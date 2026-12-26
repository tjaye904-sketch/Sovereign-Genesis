# G3 Event & Task Lifecycle Contracts — LEAP-004

- **Status:** DESIGN BASELINE — implementation follows LEAP-004.1–004.4
- **Version:** 0.1.0
- **Parent:** `engineering/LEAP-004-CHARTER.md`
- **Requirements:** ACT-001, REL-001, SUB-001
- **G2 traceability:** CT-010, CT-015, CT-019, CT-020, CT-021, CT-022, CT-044, CT-045

## 1. Purpose and boundary

Provide typed event envelopes and a deterministic task state machine that preserve the distinction between internal thought, inert proposal, authorization evidence, task state, and observed outcome. The domain model is CPU-first, process-local, and side-effect-free. It does not execute, authorize, persist, or replay external operations.

A task state such as `Authorized`, `Ready`, or `Running` is descriptive state only. It is not a trusted receipt, owner proof, permission grant, or executor command.

## 2. Typed event envelope

Every event has:

- stable opaque `EventId`;
- required `CorrelationId` for the complete workflow;
- optional `CausationId` identifying the immediate parent event;
- optional `TaskId`, required for task transition, outcome, and task audit events;
- explicit `EventKind` and schema major/minor version;
- `OccurredAt` supplied by the domain caller and `RecordedAt` assigned by a future persistence adapter;
- actor/source reference and provenance metadata;
- a typed payload whose variant must match the event kind.

Event kinds and payloads:

| Event kind | Typed payload | Meaning |
|---|---|---|
| Thought | `ThoughtPayload` | Internal observation or thought; inert |
| Proposal | `ProposalPayload` | Candidate request and canonical request digest; inert |
| AuthorizationEvidence | `AuthorizationPayload` | Reference to an authorization decision and policy version; not itself authority |
| TaskTransition | `TaskTransitionPayload` | Explicit state transition, reason, and sequence |
| Outcome | `OutcomePayload` | Observed success, failure, no-effect, or unknown result |
| Audit | `AuditPayload` | Pre-action or post-action audit state and reference |

Validation rejects empty/oversized identifiers, unsupported major versions, invalid enum values, event-kind/payload mismatches, missing correlation, missing task IDs on task events, invalid causal references, timestamps outside bounds, and oversized payloads. Serialized input is untrusted. A field named `owner`, `authorized`, `receipt`, or `trusted` does not create authority.

## 3. Task identity and idempotency

A task request binds:

- `TaskId`;
- `IdempotencyKey` scoped to the local owner/system context;
- `RequestDigest`, defined as lowercase 64-character SHA-256 hex over a canonical request representation;
- `CorrelationId`;
- creation time and deadline.

The domain library validates digest shape and compares exact values; it does not compute or authenticate the digest. Canonicalization and digest production are future adapter responsibilities.

Rules:

1. First use of a key creates one task.
2. Reuse of the same key with the same digest returns the existing task identity/state and creates no second task.
3. Reuse of the same key with a different digest is rejected as `IdempotencyConflict`.
4. A task ID cannot be rebound to a different key or request digest.
5. The key-to-task mapping remains reserved for the lifetime of the in-memory ledger; terminal state does not make the key reusable.
6. LEAP-004's ledger is process-local. Restart durability and multi-process deduplication are not claimed.

No exactly-once external side-effect guarantee is made. An idempotency key prevents duplicate domain task creation inside this ledger; it does not prove that an external adapter executed once.

## 4. Task states and transitions

States:

- `Proposed`
- `AwaitingAuthorization`
- `Authorized`
- `Ready`
- `Running`
- `Succeeded`
- `Failed`
- `Rejected`
- `Cancelled`
- `Expired`
- `OutcomeUnknown`
- `ReconciliationPending`
- `Reconciled`

Allowed transitions:

| From | Allowed next states |
|---|---|
| Proposed | AwaitingAuthorization, Rejected, Cancelled, Expired |
| AwaitingAuthorization | Authorized, Rejected, Cancelled, Expired |
| Authorized | Ready, Rejected, Cancelled, Expired |
| Ready | Running, Cancelled, Expired |
| Running | Succeeded, Failed, OutcomeUnknown, ReconciliationPending |
| OutcomeUnknown | ReconciliationPending |
| ReconciliationPending | Reconciled |
| Succeeded / Failed / Rejected / Cancelled / Expired / Reconciled | No further transition |

Every transition records the prior state, next state, reason, timestamp, and sequence. Invalid transitions fail closed. No transition is inferred from silence, presence, model output, or a serialized status field.

Additional invariants:

- `Authorized` requires a nonempty authorization reference and policy version. These are references only; the domain model does not verify them.
- `Ready` requires pre-action audit status `Recorded`, a valid authorization reference, and an unexpired deadline.
- `Running` is the logical side-effect boundary marker. It does not invoke an executor.
- Cancellation and expiry are allowed only before `Running`. Once the side-effect boundary may have been crossed, cancellation cannot promise no effect.
- `Succeeded` and `Failed` require an observed outcome and post-action audit status `Recorded`.
- `OutcomeUnknown` means an effect may have occurred but its result is not established. It blocks retry.
- `ReconciliationPending` blocks retry while outcome or audit evidence is unresolved.
- `Reconciled` requires a recorded resolution and post-action audit state `Recorded`.

## 5. Audit dependency

Pre-action audit is a gate: without a recorded pre-action audit, the task cannot become `Ready` or `Running`. A failed/unavailable pre-action audit blocks the task before the side-effect boundary.

Post-action audit is part of outcome closure. If the effect may have occurred but the outcome is unknown, the task enters `OutcomeUnknown`. If the outcome is known but post-action audit failed, the task enters `ReconciliationPending`. Neither state permits blind retry. A later reconciliation event must link to the same correlation/task identity and record the resolved outcome and audit repair.

In this Leap audit states are modeled in memory only. They are not durable audit evidence and cannot satisfy production CT-015 by themselves.

## 6. Deadlines and cancellation

- Timestamps are injected into the domain model for deterministic tests; no trusted clock is implemented.
- Deadline expiry is checked at every pre-boundary transition.
- A task that reaches its deadline before `Running` can transition to `Expired`; it cannot proceed to `Ready` or `Running`.
- Cancellation before `Running` is terminal and guarantees no action was started by this domain model.
- After `Running`, cancellation is not a terminal success path; if the effect may have started, the task must be resolved as success/failure or marked unknown and reconciled.

## 7. Concurrency and replay

The in-memory ledger serializes each mutation within one process. Duplicate task creation, conflicting idempotency reuse, and invalid state races must be deterministic. This is not a cross-process lock, durable replay protocol, or distributed exactly-once mechanism.

The append-only `CognitiveStore` journal remains unchanged in LEAP-004. Durable task replay requires a future adapter with event cursor/checkpoint, dedupe index, atomic task/event commit, recovery policy, and crash tests.

## 8. Test obligations

- Event schema, kind/payload matching, correlation/causation, task linkage, and bounds.
- Thought/proposal/authorization evidence/outcome separation.
- Duplicate event/task identifiers and malformed versions fail closed.
- Same idempotency key/same digest returns existing task; different digest rejects.
- Task ID cannot be rebound.
- Every allowed and forbidden transition; immutable transition history.
- Authorization reference and pre-action audit required before Ready.
- Deadline and cancellation before the side-effect boundary.
- No cancellation or expiry after Running.
- Unknown outcome and post-audit failure block blind retry.
- Reconciliation requires linked evidence and post-audit completion.
- Process-local concurrency serialization; no cross-process guarantee.
- No executor, persistence adapter, or external side effect is present.
