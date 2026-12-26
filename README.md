# Sovereign Intelligence

Genesis documentation and implementation baseline — 2026-12-25.

Sovereign is a bootable, AI-native operating environment in which Sovereign Intelligence is the native intelligence and primary user-interaction layer. Operating systems and compute platforms are substrates beneath it, not its identity.

This repository begins a new architectural generation. Historical repositories, branches, deployment media, and backups remain preserved as source material until inventoried, verified, and selectively migrated.

## Native cognitive and governance core
The persistence slice is in `core/cognitive_substrate/`. It provides model-independent persistent installation identity, versioned cognitive state, and a provenance-bearing append-only event journal. It is CPU-first and uses SQLite plus OpenSSL.

The first logical authority/governance slice is in `core/governance/`. It provides typed session/request/consent/approval/receipt contracts, default-deny policy evaluation, exact resource/scope constraints, short-lived one-use logical receipts, revocation, and concurrency serialization. It is separate from persistence and has no model, GPU, network, or cloud dependency. It is not production authentication or cryptographic authorization: its ledger is process-local, the test fixtures are not authenticators, and no action executor exists. See `implementation/G3-AUTHORITY-GOVERNANCE-RECORD.md`.

The first memory/epistemic domain slice is in `core/memory/`. It provides typed memory and claim records, provenance/evidence contracts, explicit epistemic states, bounded confidence metadata, temporal validity, contradiction relations, versioned correction, and terminal retraction. It is pure in-memory domain logic with no persistence adapter, live ingestion, model integration, or physical erasure. Sensitive memory persistence remains disabled until the retention/erasure design is implemented and tested. See `implementation/G3-MEMORY-EPISTEMIC-RECORD.md`.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 10
ctest --test-dir build --output-on-failure
```

See `engineering/PHASE-G3-CORE-CHARTER.md`, `implementation/COGNITIVE-SUBSTRATE-RECORD.md`, and `implementation/VERIFICATION-G3-SLICE-1.md`.

## Recovered implementation baseline
The verified historical implementation is preserved under `implementation/upstream/`, pinned to `52e9efeb5063db34a37181d4276834d6f53908d1`. See `implementation/IMPORT-MANIFEST.md`, `implementation/IMPORT-VERIFICATION.md`, `implementation/CONSTITUTIONAL-ENFORCEMENT-REVIEW.md`, and `implementation/upstream-reference/docs/`.

The import is traceable source, not automatic endorsement or direct integration. Promotion requires requirements mapping, dependency/security review, platform-boundary adaptation, and focused verification.

## Founding documents
- `constitution/FOUNDATIONAL-CONSTITUTION.md`
- `constitution/BUILD-CONSTITUTION.md`
- `constitution/MORAL-CONSTITUTION.md`
- `constitution/OWNER-RELATIONSHIP.md`
- `constitution/GOVERNANCE.md`
- `architecture/CANONICAL-ARCHITECTURE.md`
- `architecture/COGNITIVE-ARCHITECTURE-FOUNDATION.md`
- `specifications/REQUIREMENTS-REGISTRY.md`
- `engineering/PHASE-GOVERNANCE.md`
- `engineering/BUILD-VERIFICATION-STANDARD.md`
- `recovery/RECOVERY-MIGRATION-PLAN.md`
- `roadmap/GENESIS-ROADMAP.md`

## Project rules
1. The complete founding vision governs individual milestones.
2. Phases are bounded by deliverables, budgets, and evidence-based exit criteria.
3. Preserve source history and provenance; never overwrite original recovery sources.
4. Verify platform independence through contracts and tests.
5. Compilation is necessary but insufficient.
6. Make no completion claim without reproducible evidence.
7. Self-development cannot silently rewrite constitution, governance, or owner authority.
8. Intellectual independence is distinct from operational authority.
9. Security, privacy, consent, and human approval boundaries apply to every subsystem.
10. Capability claims require repeatable evaluation.

## Current status
The Genesis-native persistence slice and first logical governance slice are implemented and tested on Dell5560/Fedora 45. The governance slice is not production identity, cryptographic authorization, durable revocation, audit qualification, or an executor. Sovereign is not yet a complete reasoning system, implementation-qualified operating environment, bootable release, or claim of artificial general intelligence. Typed in-memory memory/epistemic semantics now exist, but persistent personal memory, retrieval, physical erasure, production governance, reasoning, GUI/Presence, Device Fabric, and cross-platform acceptance criteria remain open.

## Initial host
Fedora Linux 45 on Dell5560 is the initial development host only. Fedora-specific integration belongs behind a substrate adapter. The cognitive core must not depend on Fedora, NixOS, or a single OS.

## Change control
Foundational changes require a written proposal, impact analysis, documented project self-review and relevant tests, explicit owner approval, and versioned adoption. Independent review is not required under the owner project-wide verification decision dated 2026-12-26.


## Product direction

Sovereign is intended to become the primary bootable operating environment, with Sovereign-owned first-run owner enrollment and sign-in. Dual-boot is a supported adoption path. Desktop and headless server are first-class profiles of the same platform. The native GUI and persistent, recognizable, nonintrusive Sovereign Presence are foundational capabilities. The Sovereign Device Fabric coordinates independently identified, quarantined, explicitly authorized devices and nodes. These are architectural requirements; they are not yet implemented or qualified.


## Architecture and security contracts

- [G2 architecture contracts](architecture/G2-ARCHITECTURE-CONTRACTS.md) — owner-accepted authority, data-flow, interface, lifecycle, and resource design baseline.
- [G2 component catalog](architecture/G2-COMPONENT-CATALOG.md) — 18 owner-accepted logical component contracts.
- [G2 threat model](security/G2-THREAT-MODEL.md) — 26 documented threats, mitigations, and residual risks; covered by the project-wide owner verification standard.
- [G2 contract test plan](engineering/G2-CONTRACT-TEST-PLAN.md) — owner-accepted 46-case verification specification; cases remain unimplemented unless separately identified.
- [G2 owner decisions](engineering/G2-OWNER-DECISIONS.md) — owner-approved D1–D4 trust/recovery direction and explicit deferred protocol details.
- [LEAP-001 charter](engineering/LEAP-001-CHARTER.md) — G2 owner acceptance and exit criteria.
- [LEAP-001 closure evidence](engineering/LEAP-001-CLOSURE-RECORD.md) — local integration, build, and traceability record.
- [LEAP-002 charter](engineering/LEAP-002-CHARTER.md) — G3 authority/governance implementation scope.
- [LEAP-002 closure record](engineering/LEAP-002-CLOSURE-RECORD.md) — local merge and post-merge verification evidence.
- [LEAP-003 charter](engineering/LEAP-003-CHARTER.md) — G3 memory semantics and epistemic provenance scope.
- [LEAP-003 gap inventory](engineering/LEAP-003-GAP-INVENTORY.md) — existing persistence and retention constraints.
- [LEAP-003 memory contracts](architecture/G3-MEMORY-EPISTEMIC-CONTRACTS.md) — typed memory, evidence, epistemic status, and retention rules.
- [LEAP-003 implementation record](implementation/G3-MEMORY-EPISTEMIC-RECORD.md) — code, tests, and explicit limitations.
- [LEAP-003 closure record](engineering/LEAP-003-CLOSURE-RECORD.md) — local integration and post-merge verification evidence.
- [LEAP-004 charter](engineering/LEAP-004-CHARTER.md) — G3 event/task lifecycle scope.
- [LEAP-004 gap inventory](engineering/LEAP-004-GAP-INVENTORY.md) — current event journal and lifecycle gaps.
- [LEAP-004 event/task contracts](architecture/G3-EVENT-TASK-CONTRACTS.md) — typed envelopes, task states, idempotency, audit, and unknown outcomes.
- [G3 authority contracts](architecture/G3-AUTHORITY-GOVERNANCE-CONTRACTS.md) — typed boundaries, state model, and test mapping.
- [G3 authority implementation record](implementation/G3-AUTHORITY-GOVERNANCE-RECORD.md) — implementation, tests, and production limitations.
