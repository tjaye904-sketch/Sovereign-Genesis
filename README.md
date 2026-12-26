# Sovereign Intelligence

Genesis documentation and implementation baseline — 2026-12-25.

Sovereign is a bootable, AI-native operating environment in which Sovereign Intelligence is the native intelligence and primary user-interaction layer. Operating systems and compute platforms are substrates beneath it, not its identity.

This repository begins a new architectural generation. Historical repositories, branches, deployment media, and backups remain preserved as source material until inventoried, verified, and selectively migrated.

## Native cognitive substrate
The first implementation slice is in `core/cognitive_substrate/`. It provides model-independent persistent identity, versioned cognitive state, and a provenance-bearing append-only event journal. It is CPU-first and uses SQLite plus OpenSSL; it requires no language model, GPU, Ollama, network, or cloud service.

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
The Genesis-native cognitive substrate slice 1 is implemented and verified on Dell5560/Fedora 45. It is a persistent foundation primitive, not yet a complete reasoning system, implementation-qualified operating environment, bootable release, or claim of artificial general intelligence. Remaining memory, epistemic, governance, reasoning, and cross-platform acceptance criteria are still open.

## Initial host
Fedora Linux 45 on Dell5560 is the initial development host only. Fedora-specific integration belongs behind a substrate adapter. The cognitive core must not depend on Fedora, NixOS, or a single OS.

## Change control
Foundational changes require a written proposal, impact analysis, independent review, explicit owner approval, and versioned adoption.


## Product direction

Sovereign is intended to become the primary bootable operating environment, with Sovereign-owned first-run owner enrollment and sign-in. Dual-boot is a supported adoption path. Desktop and headless server are first-class profiles of the same platform. The native GUI and persistent, recognizable, nonintrusive Sovereign Presence are foundational capabilities. The Sovereign Device Fabric coordinates independently identified, quarantined, explicitly authorized devices and nodes. These are architectural requirements; they are not yet implemented or qualified.


## Architecture and security contracts

- [G2 architecture contracts](architecture/G2-ARCHITECTURE-CONTRACTS.md) — owner-accepted authority, data-flow, interface, lifecycle, and resource design baseline.
- [G2 component catalog](architecture/G2-COMPONENT-CATALOG.md) — 18 owner-accepted logical component contracts.
- [G2 threat model](security/G2-THREAT-MODEL.md) — 26 documented threats, mitigations, and residual risks; independent review waived as a G2 prerequisite by owner.
- [G2 contract test plan](engineering/G2-CONTRACT-TEST-PLAN.md) — owner-accepted 46-case verification specification; cases remain unimplemented unless separately identified.
- [G2 owner decisions](engineering/G2-OWNER-DECISIONS.md) — owner-approved D1–D4 trust/recovery direction and explicit deferred protocol details.
- [LEAP-001 charter](engineering/LEAP-001-CHARTER.md) — G2 owner acceptance and exit criteria.
- [LEAP-001 closure evidence](engineering/LEAP-001-CLOSURE-RECORD.md) — build, traceability, waiver, and residual-risk record.
