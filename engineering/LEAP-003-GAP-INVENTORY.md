# LEAP-003.1 — Memory, Provenance, and Retention Gap Inventory

- **Status:** COMPLETE — current persistence API, schema, tests, and memory requirements inspected
- **Branch baseline:** `69f026f6823b75293050f4ee60039908d9c9c0653b7d42e2318344f0e749096c`
- **Host:** Dell5560 / Fedora Linux 45
- **Scope:** `core/cognitive_substrate/` and current memory/epistemic requirements; no storage code changed

## 1. Existing persistence surface

The only persistent cognitive substrate is `core/cognitive_substrate/`, built as `sovereign_cognitive_substrate`. Its public API is `core/cognitive_substrate/include/sovereign/cognitive_store.hpp`; implementation is `core/cognitive_substrate/src/cognitive_store.cpp`.

| Existing element | Implemented behavior | Memory-semantic gap |
|---|---|---|
| `SystemIdentity` | Stable UUID, schema version, creation time, integrity digest | Identifies the installation, not a person, source, memory owner, or claim author |
| `CognitiveState` | One versioned JSON document with monotonically increasing revision and update timestamp | No typed memory records, per-record identity, provenance, sensitivity, retention, or claim status |
| `EventInput` / `EventRecord` | Event class/type, timestamp, source ID, trust label, provenance JSON, payload JSON, sequence and hash-chain fields | Source/trust/provenance are caller-provided strings/JSON; no schema or source authentication |
| `CognitiveStore::append_event` | Validates field lengths and JSON syntax; appends to journal | No memory-specific validation, epistemic transitions, relations, retention, or access control |
| `CognitiveStore::update_state` | Optimistic revision update and state-transition event in one SQLite transaction | Updates the entire state document; no per-memory correction or supersession model |
| `CognitiveStore::events(limit)` | Returns latest bounded page, ascending within that page; limit 1–10,000 | No cursor, filtering by memory/claim, relation traversal, or retrieval semantics |
| `verify_integrity()` | SQLite quick check, identity/state digests, event hash chain, journal-head and append-only guard checks | Integrity proves local consistency, not truth, source authenticity, or epistemic validity |

The current event classes are `Thought`, `Proposal`, `AuthorizationRecord`, `ActionOutcome`, and `StateTransition`. They classify journal entries only. `AuthorizationRecord` is not authority. No `MemoryRecord`, `Claim`, `EvidenceRef`, `ProvenanceChain`, `EpistemicStatus`, `Confidence`, `TemporalValidity`, `RetentionClass`, or `SensitivityClass` exists in the native API.

## 2. Current schema and durability behavior

The SQLite schema contains four tables:

- `system_identity`: singleton installation identity and integrity hash.
- `cognitive_state`: singleton versioned JSON document and integrity hash.
- `event_journal`: append-only ordered records with source/trust/provenance/payload JSON and SHA-256 predecessor/event hashes.
- `journal_head`: singleton sequence/hash anchor for the current journal tail.

`event_journal_no_update` and `event_journal_no_delete` triggers reject ordinary row mutation. Startup refuses to open the database if either trigger is missing, and verifies the complete event chain. State changes are mutable but revisioned and atomically paired with an internal journal event. The database uses SQLite WAL and FULL synchronous durability, owner-only POSIX file permissions, and no-follow open behavior.

Important limitation: the database is not encrypted at rest. The event journal is append-only; a normal API cannot physically delete a memory payload. A tombstone could hide a record from future reads but would not erase the original payload from the database, WAL, snapshots, or backups. Privileged modification of the database can bypass ordinary triggers; the startup chain check detects many but not all complete-history rewrites.

## 3. Existing validation and tests

The store validates event class range, nonempty/bounded event type, timestamp/source/trust string lengths, JSON syntax, and maximum provenance/payload sizes. It does not parse timestamps, validate provenance structure, authenticate source identity, or validate memory semantics.

The current cognitive persistence unit suite has 13 named scenarios. CTest exposes three entries: the unit suite plus separate-process writer and reader continuity checks. Tests cover:

- identity/state/event restart continuity;
- invalid JSON and revision conflict;
- event and identity/state tampering;
- unsupported and unversioned schema fail-closed behavior;
- atomic state/event rollback;
- bounded latest-event paging;
- UTF-8 database paths and symlink refusal;
- missing append-only guard and ordinary journal mutation rejection;
- `AuthorizationRecord` being evidence only.

No current test exercises typed memory kinds, claim/evidence relations, epistemic state transitions, confidence calibration, contradiction handling, temporal freshness, sensitivity, retention, correction/retraction lineage, owner-controlled forgetting, or physical erasure.

## 4. Requirements traceability

| Requirement | Existing evidence | Remaining work |
|---|---|---|
| MEM-001 — governed persistent memory with provenance | Versioned JSON state and provenance-bearing append-only event journal | Typed records, per-record provenance, retrieval, retention, correction, deletion/erasure, owner controls |
| EPI-001 — distinguish knowledge/inference/assumption/uncertainty/unknown | Caller-supplied event source/trust/provenance metadata | Explicit epistemic status, evidence requirements, calibrated confidence, conflict and retraction semantics |
| SELF-001 — counter-evidence, correction, retraction | No native support beyond append-only event history | Claim relations, contradiction representation, versioned correction and retraction, counter-evidence tests |
| ACT-001 — thought/proposal/authorization/action separation | Event classes distinguish Thought, Proposal, AuthorizationRecord, ActionOutcome | No memory API may treat any event class or model output as authority or verified truth |

## 5. Retention and erasure decision boundary

The append-only journal and owner-controlled forgetting have conflicting requirements if memory payloads are stored directly in the journal. A tombstone alone is not physical erasure. A safe deletion design must account for the main database, WAL, snapshots, backups, exported bundles, and recovery copies. Per-record encryption/key destruction is a possible future design, but requires key lifecycle, backup, metadata-leakage, and crash-recovery analysis; it is not assumed by this inventory.

Until the retention/erasure ADR is accepted and tested:

- do not add sensitive real-world memory payloads to `CognitiveStore`;
- do not claim a tombstone physically deletes data;
- do not add a DELETE API that silently bypasses append-only guarantees;
- implement the first memory slice as typed domain values and validation only, using synthetic fixtures;
- defer persistent memory adapter integration and physical erasure.

## 6. Inventory conclusion

The current store is a durable identity/state/event substrate, not a semantic memory system. Its event journal can preserve provenance-shaped metadata, but it cannot establish provenance authenticity or epistemic status. The next safe step is a pure typed memory/epistemic domain layer with explicit evidence, uncertainty, temporal validity, conflict, correction, and retention contracts. Storage integration follows only after the owner-controlled erasure model is decided.
