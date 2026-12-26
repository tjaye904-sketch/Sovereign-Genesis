# LEAP-004.1 — Event, Task, Replay, and Audit Gap Inventory

- **Status:** COMPLETE — event API, schema, append path, query path, tests, and G2 contract cases inspected
- **Branch baseline:** `8a4a578432cfa6eb02b54d1cc2990d7b11d315de0e72116674edd200d5e8d778`
- **Host:** Dell5560 / Fedora Linux 45
- **Scope:** `core/cognitive_substrate/`, G2 event/task contracts, and current CTest coverage; no runtime code changed

## 1. Existing event vocabulary

`core/cognitive_substrate/include/sovereign/cognitive_store.hpp` exposes:

- `EventClass`: `Thought`, `Proposal`, `AuthorizationRecord`, `ActionOutcome`, `StateTransition`.
- `EventInput`: event class, generic event type string, occurred-at string, source ID, trust label, provenance JSON, payload JSON.
- `EventRecord`: generated event UUID, monotonic journal sequence, event class/type, occurred-at, source/trust/provenance/payload, previous hash, event hash, and recorded-at time.

The event classes distinguish broad categories, but the event payload remains generic JSON. There is no typed event envelope, per-event schema version, correlation ID, causation ID, task ID, request ID, idempotency key, canonical request digest, deadline, cancellation token, or typed task state.

`AuthorizationRecord` is journal evidence only. Existing tests explicitly establish that appending an authorization record does not grant authority. `ActionOutcome` is a generic event class; it does not enforce a task transition, side-effect boundary, or pre/post audit correlation.

## 2. Durable event-journal behavior

`CognitiveStore::append_event` validates the input and appends a new event in a SQLite transaction. The internal append path:

1. generates a fresh UUID for every append;
2. assigns the next journal sequence;
3. reads the current journal-head hash;
4. hashes the sequence, event ID, class/type, timestamp, source/trust, provenance, payload, and predecessor hash;
5. inserts the event and advances the journal head in the same transaction.

The journal is append-only under ordinary SQL through no-update/no-delete triggers. Startup verifies the chain and guard presence. `CognitiveStore::update_state` atomically updates the singleton state revision and appends a `StateTransition` event.

Important limits:

- `append_event` always creates a new UUID; it accepts no idempotency key and does not deduplicate requests.
- The append API returns no existing event/outcome for a repeated request.
- The hash chain proves local journal consistency, not exactly-once execution or event authenticity.
- `occurred_at` is a caller-provided string; the store checks length but does not parse or authenticate time.
- source ID, trust label, provenance JSON, and payload JSON are caller-provided; JSON syntax is validated, not event-specific schema.
- the event table has no task state or idempotency index.

## 3. Query and replay limits

`CognitiveStore::events(limit)` returns the latest bounded page (1–10,000), ordered ascending within that page. There is no cursor, offset, event-ID lookup, task/correlation filter, idempotency lookup, replay checkpoint, or consumer offset. This is suitable for bounded recent inspection but not a complete task replay or durable deduplication protocol.

## 4. Existing tests

The current cognitive persistence unit suite has 13 named scenarios; CTest also runs separate-process writer and reader continuity checks. Existing tests cover:

- append and restart continuity;
- bounded latest-event paging;
- event hash-chain and payload tamper detection;
- append-only trigger presence and ordinary mutation denial;
- atomic state/event transaction behavior;
- invalid event class/JSON/size and schema failures;
- `AuthorizationRecord` being evidence only, not authority.

No existing test covers typed task state transitions, correlation/causation, idempotency, same-key/different-digest rejection, task deadlines, cancellation, interrupted/unknown outcomes, reconciliation, audit dependency policy, or concurrent task transition serialization.

## 5. G2 contract mapping

| G2 case | Existing support | LEAP-004 boundary |
|---|---|---|
| CT-010 thought/proposal/action separation | Event classes exist; no executor is connected; `AuthorizationRecord` is evidence only | Typed event kinds and inert proposal semantics; no action executor |
| CT-015 audit dependency | Hash-chained journal and atomic state/event transaction exist | Define pre/post audit failure states; no durable action authorization or side effect |
| CT-019 idempotency | No idempotency key or request digest | Process-local key/digest conflict semantics only; durable dedupe deferred |
| CT-020 unknown execution outcome | No task outcome state | Model `OutcomeUnknown` and reconciliation states; no actual external execution |
| CT-021 typed errors | CognitiveStore has typed `StoreError`; no task transition error model | Typed lifecycle errors and deterministic denial behavior |
| CT-022 deadline/cancellation | No deadline or cancellation state | Deterministic domain deadlines/cancellation; no executor |
| CT-044 pre/post audit consistency | Journal events have sequence/hash but no correlation/task IDs | Correlated intent/authorization/outcome envelope and unresolved post-audit state |
| CT-045 receipt-consumption serialization | Governance core has process-local receipt consumption; no task/executor integration | Domain serialization contract only; production receipt consumption remains deferred |

## 6. Required domain boundary

The safe next step is a separate CPU-first, process-local event/task domain library that defines typed envelopes, state transitions, idempotency conflicts, deadlines, cancellation, audit states, and unknown outcomes. It must not write task payloads to the event journal or execute actions in this Leap. A later persistence adapter must specify durable deduplication, replay checkpoints, task history recovery, audit retention, and crash semantics before use.

A task marked `Authorized` or `Ready` is descriptive domain state only. It does not mint a receipt, validate owner identity, or authorize an external side effect. A task marked `Running` in tests does not launch a process or invoke an adapter.
