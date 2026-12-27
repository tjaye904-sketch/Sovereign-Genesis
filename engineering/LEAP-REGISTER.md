# Sovereign Genesis Leap Register

This register is the authoritative index of Leap lifecycle state. A Leap is a bounded, coherent outcome decomposed into parts whose verified completion collectively satisfies the Leap acceptance criteria.

## Active Leap

LEAP-004 — G3 Event & Task Lifecycle Contracts (`leap/004-g3-event-task-lifecycle`), active on clean local baseline `8a4a578432cfa6eb02b54d1cc2990d7b11d315de0e72116674edd200d5e8d778`.

| ID | Name | Branch | Baseline | Status | Closure evidence |
|---|---|---|---|---|---|
| LEAP-004 | G3 Event & Task Lifecycle Contracts | `leap/004-g3-event-task-lifecycle` | Local `main` `8a4a578` | ACTIVE | `engineering/LEAP-004-CHARTER.md` |
| LEAP-003 | G3 Memory Semantics & Epistemic Provenance | `leap/003-g3-memory-semantics-epistemic-provenance` (deleted after merge) | Local `main` `69f026f` | CLOSED | Merge `ff01162`; Release `-Werror` build 28/28, CTest 5/5; closure record |
| LEAP-002 | G3 Authority & Governance Boundary | `leap/002-g3-authority-governance-boundary` (deleted after merge) | Local `main` `f15a486` | CLOSED | Merge `481bdff`; Release `-Werror` build 18/18, CTest 4/4; closure record |
| LEAP-001 | Architecture Contracts & Threat Model | `leap/001-architecture-contracts-threat-model` (deleted after merge) | Local `main` before G2 merge | CLOSED | Merge `af79dda`; Release build 8/8, CTest 3/3; closure record |
| LEAP-000 | Genesis Repository Governance & Baseline | `leap/000-governance-and-baseline` (deleted after merge) | Unborn `main`; one-time bootstrap exception | CLOSED | Historical SHA-256 main synchronization; Release build, CTest 3/3, object integrity, and remote refs verified |

## Leap lifecycle rules

- Exactly one active Leap at a time; no parallel or overlapping Leaps without explicit owner-approved exception.
- Each Leap has exactly one dedicated branch, created from the latest verified, clean local `main`.
- All required parts belong to their parent Leap and are completed on its branch.
- Every part has a scope, dependencies, owner, acceptance criteria, verification evidence, and completion status.
- New work discovered outside the approved Leap is recorded for a later Leap; it does not silently expand the active scope.
- A Leap is not complete until every required part is integrated and verified, all relevant documents are updated, the final commit exists, and the branch is merged into `main`.
- After local merge, verify `main`, preserve a local tag/backup, clean the completed branch, and only then authorize the next Leap. Remote synchronization is not required.
- An open Leap branch found by an incoming agent is presumed to be the active unfinished Leap and must be inherited and completed before new work starts.
- Multiple or conflicting open Leap branches trigger an audit and preservation exercise; do not guess, abandon, duplicate, or delete.

## Completed Leaps

- **LEAP-003 — G3 Memory Semantics & Epistemic Provenance** — CLOSED 2026-12-26. Implementation commit `40c2445`; local merge `ff01162`; post-merge Release `-Werror` build 28/28 and CTest 5/5 passed. Evidence: `engineering/LEAP-003-CLOSURE-RECORD.md` and `implementation/G3-MEMORY-EPISTEMIC-RECORD.md`.

- **LEAP-002 — G3 Authority & Governance Boundary** — CLOSED 2026-12-26. Implementation commit `6293050`; local merge commit `481bdff`; fresh post-merge Release `-Werror` build 18/18 and CTest 4/4 passed. Evidence: `engineering/LEAP-002-CLOSURE-RECORD.md` and `implementation/G3-AUTHORITY-GOVERNANCE-RECORD.md`.

- **LEAP-001 — Architecture Contracts & Threat Model** — CLOSED 2026-12-26. G2 owner-accepted design; local merge `af79dda34976c53237a33027f04be9b53961e24b11e01bd0691c4e8837bc9816`; post-merge Release build 8/8 and CTest 3/3 passed. Remote synchronization intentionally omitted. Evidence: `engineering/LEAP-001-CLOSURE-RECORD.md`.

- **LEAP-000 — Genesis Repository Governance & Baseline** — CLOSED 2026-12-25. All acceptance criteria passed; main is synchronized to the SHA-256 GitHub remote; merged branch removed. Evidence: `HANDOFF.md`, `engineering/PROJECT-STATUS.md`, and `engineering/GIT-OBJECT-FORMAT-MIGRATION.md`.

## Planned roadmap alignment

LEAP-000 through LEAP-003 are closed. LEAP-004 is the active G3 event/task lifecycle charter. The existing G0–G9 Genesis roadmap remains the high-level capability roadmap. Each approved roadmap milestone is delivered as a Leap with its own branch and decomposed parts. LEAP-000 is a one-time repository bootstrap/governance Leap required to establish the delivery controls before the numbered capability Leaps proceed.


### LEAP-001 required parts

| Part | Scope | Status | Evidence / exit condition |
|---|---|---|---|
| 001.1 | Component, asset, actor, and dependency inventory | COMPLETE | 18 components, 9 trust zones, 14 assets, 12 actor classes inventoried; detailed catalog in `architecture/G2-COMPONENT-CATALOG.md` |
| 001.2 | Trust zones, data flows, provenance, and retention | COMPLETE | 8 data flows, data classes, provenance and egress controls drafted |
| 001.3 | Authority, consent, and action lifecycle | COMPLETE | Authority matrix and explicit approval/action lifecycle drafted |
| 001.4 | Interface, versioning, error, and failure contracts | COMPLETE | Typed vocabulary, schema evolution, errors, idempotency and concurrency semantics drafted |
| 001.5 | Boot/session lifecycle and resource budgets | COMPLETE | 9 lifecycle states and provisional resource budgets drafted |
| 001.6 | Threat analysis and mitigations | COMPLETE | 26 threat scenarios, mitigations and residual risks drafted |
| 001.7 | Contract test plan, traceability, and owner decisions | COMPLETE | 46 contract cases mapped; D1–D4 owner-approved; project-wide tests/self-review standard recorded |
| 001.8 | Documentation, consistency checks, and closure | COMPLETE | Local merge `af79dda`; post-merge Release build 8/8 and CTest 3/3 |

### LEAP-000 required parts

| Part | Scope | Status | Evidence / exit condition |
|---|---|---|---|
| 000.1 | Preserve inherited baseline and establish repository state | COMPLETE | Pre-change recovery archive and verified historical source baseline recorded |
| 000.2 | Repository, Leap, commit, worktree, and cross-agent governance | COMPLETE | Governance policies and checklists in docs/governance/ |
| 000.3 | Align founding architecture with primary OS, owner identity, desktop/server profiles, Device Fabric, and Presence | COMPLETE | Foundational constitution, owner relationship, canonical architecture, requirements registry |
| 000.4 | Session-start project status and evidence refresh | COMPLETE | engineering/PROJECT-STATUS.md; Release build and 3/3 CTest pass in this session |
| 000.5 | Final review, initial commit, main integration, remote synchronization, and post-merge verification | COMPLETE | SHA-256 history translated and verified; Release build and CTest 3/3 pass; main pushed and remote ref verified; merged Leap branch deleted |

### LEAP-000 acceptance criteria

- The inherited source and working files are preserved; no historical source is overwritten.
- Governance defines one active Leap branch, takeover continuity, documentation-first/documentation-closeout, and main-branch return.
- The architecture explicitly defines primary-OS direction, owner identity, first-class desktop/server profiles, Device Fabric, and persistent nonintrusive Presence.
- Requirements and project status distinguish planned/design work from implemented and verified work.
- Release build and all applicable CTest tests pass.
- Complete diff and secret/artifact review pass.
- Initial commit is made only after all closure documentation and tests are complete.
- Integrated main is verified and synchronized; no next Leap begins until closure.


## LEAP-002 required parts

| Part | Scope | Status | Evidence / exit condition |
|---|---|---|---|
| 002.1 | Cognitive persistence API and authority gap inventory | COMPLETE | `engineering/LEAP-002-GAP-INVENTORY.md` |
| 002.2 | Typed authority/session/consent/policy/approval/grant/receipt contracts | COMPLETE | `architecture/G3-AUTHORITY-GOVERNANCE-CONTRACTS.md` |
| 002.3 | Bounded ADRs for deferred identity and cryptographic protocols | COMPLETE | ADR-0003 in-process boundary; ADR-0004 production crypto deferral |
| 002.4 | CPU-first governance/authorization core | COMPLETE | `core/governance/`; no model/network/OS-specific dependency; no executor |
| 002.5 | Contract, negative, concurrency, replay, and failure tests | COMPLETE | 15 governance scenarios; Release `-Werror` CTest 4/4; 50 repeated runs; GCC `-fanalyzer -Werror` CTest 4/4; CT-019 only partial |
| 002.6 | Documentation, self-review, and local integration | COMPLETE | Local merge `481bdff`; post-merge Release `-Werror` build 18/18 and CTest 4/4 |


## LEAP-003 — G3 Memory Semantics & Epistemic Provenance

Charter: `engineering/LEAP-003-CHARTER.md`; closure evidence: `engineering/LEAP-003-CLOSURE-RECORD.md`. The branch is created from clean local `main` after the charter and handoff updates are committed. Scope begins with typed memory, epistemic status, provenance, temporal validity, correction/retraction, and owner-controlled retention/erasure design. No model integration or sensitive-data persistence.


### LEAP-003 required parts

| Part | Scope | Status | Evidence / exit condition |
|---|---|---|---|
| 003.1 | Existing memory/persistence inventory | COMPLETE | `engineering/LEAP-003-GAP-INVENTORY.md`; append-only deletion/erasure risks recorded |
| 003.2 | Typed memory and epistemic contracts | COMPLETE | `architecture/G3-MEMORY-EPISTEMIC-CONTRACTS.md` |
| 003.3 | Epistemic invariants and transitions | COMPLETE | Contract sections 2–8 define status, evidence, confidence, conflict, correction, and temporal rules |
| 003.4 | Retention/erasure ADR | COMPLETE | ADR-0005 defers persistence until owner-controlled erasure is designed and tested |
| 003.5 | CPU-first typed memory library | COMPLETE | `core/memory/`; 16 deterministic scenarios; no storage/model/network dependency |
| 003.6 | Verification and local integration | COMPLETE | Local merge `ff01162`; post-merge Release `-Werror` 28/28 and CTest 5/5; pre-merge tests repeated 50x and GCC analyzer passed |


## LEAP-004 — G3 Event & Task Lifecycle Contracts

Charter: `engineering/LEAP-004-CHARTER.md`. Scope begins with existing event/task inventory, typed event envelopes, task state transitions, idempotency/replay, deadlines/cancellation, and unknown outcomes. No executor or external side effects.


### LEAP-004 required parts

| Part | Scope | Status | Evidence / exit condition |
|---|---|---|---|
| 004.1 | Existing event/task inventory | COMPLETE | `engineering/LEAP-004-GAP-INVENTORY.md`; event journal, task gaps, and CT mapping recorded |
| 004.2 | Typed event envelope contracts | COMPLETE | `architecture/G3-EVENT-TASK-CONTRACTS.md` |
| 004.3 | Task state machine | COMPLETE | Contract sections 4–6; states, transitions, audit, deadlines, cancellation, unknown outcomes |
| 004.4 | Idempotency/replay/audit ADRs | COMPLETE | ADR-0006 and ADR-0007
| 004.5 | CPU-first event/task domain library | PLANNED | Compiled library and deterministic tests |
| 004.6 | Verification and local integration | PLANNED | Release build, CTest, analyzer, docs, local merge |
