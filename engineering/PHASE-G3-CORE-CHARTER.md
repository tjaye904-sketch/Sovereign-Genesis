# G3 implementation charter — persistent cognitive substrate, slice 1

- Status: IMPLEMENTED, COMMITTED IN BASELINE, AND HOST-VERIFIED; slice 1 acceptance evidence recorded
- Opened: 2026-12-25
- Target host: Dell5560, Fedora 45
- Alignment: Genesis G3 — platform-independent core skeleton
- Historical source baseline: `52e9efeb5063db34a37181d4276834d6f53908d1`

## Objective
Implement the smallest useful Sovereign-owned cognitive substrate: stable system identity, explicitly versioned cognitive state, durable provenance-bearing event history, restart continuity, integrity verification, and fail-closed handling of unsupported or corrupted state. The core runs on CPU without a model, GPU, Ollama, cloud service, or distribution-specific API.

## Requirements in scope
- ID-001 — Sovereign identity belongs to the native system.
- MEM-001 — persistent state and event history with provenance.
- EPI-001 — preserve source and trust labels with recorded information.
- ACT-001 — distinguish thought, proposal, authorization evidence, and action outcome; a record does not grant authority.
- MODEL-001 — no mandatory GPU or model runtime.
- REL-001 — reproducible build and test evidence.
- SUB-001 — platform-neutral storage API.

## Deliverables
1. C++23 cognitive-store library using SQLite and OpenSSL.
2. Persistent random system identifier, identity schema version, and creation timestamp.
3. Versioned JSON cognitive state with optimistic revision checks.
4. Append-only event journal with event ID/class, source, trust label, provenance, timestamp, and SHA-256 predecessor chain.
5. Atomic state-plus-event updates, SQLite FULL synchronous durability, integrity checks, and fail-closed startup.
6. Tests for separate-process restart persistence, invalid input, revision conflict, identity/state/event tampering, unsupported and foreign database identity rejection, atomic rollback, symlink refusal, bounded event paging, provenance, and record/authority separation.
7. Updated architecture, requirements, implementation map, and verification evidence.

## Explicit exclusions
No reasoning engine, LLM, model router, model weights, GPU runtime, network service, sensor, scheduler, autonomous action, external executor, permission grantor, or governance/constitutional mutator. No historical source migration or boot integration. No claim of tamper-proof storage against an attacker able to rewrite the complete local database and all local checkpoints. No automatic schema migration.

## Acceptance criteria
- Clean CMake configure and build succeeds on the host.
- Focused CTest suite passes.
- Identity, state, and event history survive store/process restart.
- Invalid JSON, stale revisions, unsupported schemas, and modified journal entries fail closed without silent repair.
- State and its journal record commit atomically.
- Core has no model, GPU, network, or OS-specific linked dependency.
- Historical import and recovery archives remain unchanged.
- Exact commands and outcomes are recorded.

## Resource budget
No inference or training; no background service; no network requirement; temporary test databases; caller-selected persistent storage.

## Exit rule
Slice 1 is implemented, included in the canonical Genesis history, and host-verified by the recorded Release build and focused tests. Its scope is limited to persistence and integrity; it does not implement authentication, policy, consent, authorization, or execution. LEAP-002 adds a separate logical in-process authority/governance core; it remains non-production and has no executor. LEAP-002 delivered and locally integrated the logical authority/governance core. LEAP-003 now provides a typed in-memory memory/epistemic domain layer; persistent memory, retrieval, source authentication, calibrated confidence, and physical erasure remain deferred. The next G3 boundary is LEAP-004 event/task lifecycle contracts, followed by production identity/cryptographic trust and platform adapters—not model integration. Independent review is not required under the owner project-governance decision.
