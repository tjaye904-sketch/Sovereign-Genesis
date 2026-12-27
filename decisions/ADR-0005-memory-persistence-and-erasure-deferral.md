# ADR-0005 — Defer Persistent Memory Writes Until Erasure Semantics Are Defined

- **Status:** ACCEPTED DEFERRAL for LEAP-003
- **Date:** 2026-12-26
- **Decision owner:** Sovereign project owner (implementation authority within LEAP-003)

## Context

The current `CognitiveStore` uses an append-only event journal with SQL triggers that reject ordinary UPDATE and DELETE. It is tamper-evident against ordinary/partial mutation, but it is not encrypted at rest. A memory payload written into the journal remains in the database and may also remain in the WAL, snapshots, backups, exports, and recovery bundles. A tombstone can hide a record but cannot physically erase the original bytes.

Sovereign requires owner-controlled memory retention, correction, retraction, and forgetting. Those requirements cannot be met by claiming that an append-only tombstone is physical deletion.

## Decision

LEAP-003 will implement typed memory-domain values, provenance, epistemic validation, temporal semantics, and logical correction/retraction lineage without adding a persistence adapter. It will use synthetic test data only. No sensitive real-world memory payload is to be persisted until a separate storage/erasure design is implemented and tested.

Possible future strategies include encrypted per-record payloads with per-record data-encryption keys and key destruction, mutable encrypted storage with a separate tamper-evident audit trail, or a hybrid. No algorithm, key hierarchy, backup protocol, or erasure guarantee is selected by this ADR.

## Consequences

- No change is made to the append-only guarantees of `CognitiveStore`.
- No memory payload is written to SQLite by the LEAP-003 domain library.
- Logical retraction is not represented as physical erasure.
- Future storage work must account for the main database, WAL, snapshots, backups, exports, and recovery bundles.
- Owner deletion requests must have explicit semantics and truthful completion status; the system must not claim bytes were erased unless the storage and backup lifecycle proves it.
