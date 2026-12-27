# Sovereign Genesis — Engineering Handoff

**Handoff state:** LEAP-001 / G2 and LEAP-002 / G3 Authority & Governance Boundary are closed and locally integrated. LEAP-003 / G3 Memory Semantics & Epistemic Provenance is closed and locally integrated at `ff01162`. LEAP-004 / G3 Event & Task Lifecycle Contracts is chartered and becomes active after the charter commit.
**Updated:** 2026-12-26 local
**Repository:** `$HOME/Projects/sovereign-intelligence`
**Host:** Dell5560, Fedora Linux 45
**Current checkout:** `leap/004-g3-event-task-lifecycle` at `aba741a`
**LEAP-002 branch baseline:** `f15a486147fa533c1684df7c6f0c7e691f167a97747d0e2afb330aef41f49f9b` (clean local main after LEAP-001 closeout)
**LEAP-002 implementation commit:** `629305038bad35431bff37ee506a008f26dd57e336b3f4138db33c434ffbfe27`
**LEAP-002 merge commit:** `481bdffae6f785626495c1af5dad1edcb8fbc447cb51bbb21fe193afeda148c0`
**Active branch:** `leap/004-g3-event-task-lifecycle`
**Preserved SHA-1 source tip:** `ed4001e465c3cdbdf85be30e97d6dd7f3b08efef`
**Historical remote:** `origin` is preserved as metadata only; no remote operation is required
**Historical source baseline:** `52e9efeb5063db34a37181d4276834d6f53908d1`

## Mission — authoritative direction

Sovereign is intended to become an independent, bootable, AI-native operating environment. Sovereign Intelligence is the native intelligence, operations, and interaction layer; Linux and other operating systems are replaceable infrastructure substrates, not Sovereign's identity. The intended product is ultimately the primary OS with its own owner sign-in, while supporting safe dual-boot adoption and desktop, server, and federated device deployments.

The founding intelligence pillars are Reasoning, Memory, Curiosity, Governance, and Awareness. The system may describe the owner's state; it may never define the owner's intent. Intelligence and operational authority remain separate. Owner approval is required for sensitive actions, protected policy changes, and consequential device operations.

Sovereign must have a polished native GUI and persistent, recognizable, nonintrusive Presence. Desktop and server are first-class deployment profiles of the same intelligence architecture. A Device Fabric coordinates trusted devices using device identity, quarantine, capability grants, and explicit authorization. Local operation must remain useful without a mandatory remote server or cloud model.

## Project workflow decisions

- All development, Git branching, commits, merges, tags, backups, and verification remain local unless the owner changes this direction.
- GitHub is not a project dependency. Preserve existing remotes and tracking refs; do not fetch, push, create PRs, or require remote approvals. Do not delete remote configuration without explicit approval.
- Project-owned automated tests, static/security checks, traceability checks, and documented self-review are sufficient for all project acceptance gates. Independent review is not required.
- Reports must distinguish implemented, compiled, tested, self-reviewed, verified, qualified, deployed, and operational states. Never claim a test passed if it was not executed.
- Owner approval remains required for protected principles, authority boundaries, sensitive permissions, and consequential actions.

The full owner decision is recorded in `engineering/PROJECT-GOVERNANCE-DECISION-2026-12-26.md`.

## Completed Leap — LEAP-001

**LEAP-001 — Architecture Contracts & Threat Model** is CLOSED.

- G2 design baseline includes 18 logical component contracts, 9 trust zones, 8 data flows, 14 protected assets, 12 actor classes, 26 threat scenarios, and 46 proposed contract cases.
- Owner decisions D1=B, D2=B, D3=B, D4=D are recorded. Concrete cryptographic protocol details remain deferred to bounded ADRs.
- Local merge commit: `af79dda34976c53237a33027f04be9b53961e24b11e01bd0691c4e8837bc9816`.
- Post-merge Release build: PASS, 8/8 steps. CTest: PASS, 3/3.
- The 46 G2 contract cases are a design/verification specification; they are not claimed as implemented or passed.
- Remote synchronization was intentionally not performed. Local preservation tags protect the pre-integration main and feature tip.
- Full evidence: `engineering/LEAP-001-CLOSURE-RECORD.md`.

## Existing G3 implementation

The native cognitive substrate exists under `core/cognitive_substrate/`. It provides persistent system identity, versioned JSON cognitive state, provenance-bearing append-only event history, transactional state/history updates, restart continuity, and integrity checks. Its API is a persistence primitive only. It does not implement authentication, consent, policy evaluation, authorization receipts, a reasoning engine, or action execution.

Historical upstream remains quarantined under `implementation/upstream/`; 689 source files from baseline `52e9efeb5063db34a37181d4276834d6f53908d1` are preserved as reference, not automatically accepted implementation. The original SHA-1 repository archive and migration map must remain intact.

## Completed Leap — LEAP-002

**LEAP-002 — G3 Authority & Governance Boundary (CLOSED)**

Charter: `engineering/LEAP-002-CHARTER.md`.
Branch: `leap/002-g3-authority-governance-boundary` (completed and locally integrated at `481bdff`).
Objective: implement a CPU-first, model-independent authority/governance boundary that separates cognition and proposals from authentication, consent, policy decisions, owner approval, scoped grants, and authorization receipts. No executor or external side effect is in scope.

### Completed design work

- `engineering/LEAP-002-GAP-INVENTORY.md` documents the existing persistence API, build graph, test coverage, and authority gaps.
- `architecture/G3-AUTHORITY-GOVERNANCE-CONTRACTS.md` defines typed platform-neutral contracts, invariants, state transitions, error semantics, and G2 test mapping.
- `decisions/ADR-0003-g3-authority-core-boundary.md` selects a separate in-process CPU-first library for this bounded slice.
- `decisions/ADR-0004-g3-production-receipt-crypto-deferral.md` defers production cryptographic receipts and key lifecycle.

### Implemented slice

- `core/governance/` provides typed session/request/consent/approval/receipt contracts, default-deny policy, exact resource/scope allow-lists, expiry, revocation, one-use consumption, request idempotency, and concurrency serialization.
- Test evidence: `implementation/G3-AUTHORITY-GOVERNANCE-RECORD.md`.

### Remaining closure scope

- Complete implementation record, G2 traceability, self-review, and commit.
- Add deterministic positive, negative, expiry, revocation, concurrency, replay, and failure tests mapped to applicable G2 CT cases.

### Excluded

- Production passkey/FIDO2, TPM/HSM provisioning, hardware signing, key custody lifecycle, and offline recovery ceremony.
- Production owner authenticator, trusted GUI approval surface, biometrics, sensors, or live external actions.
- Executor, shell/process launch, connector mutation, Device Fabric enrollment, model integration, GPU, boot, installer, or host security changes.

Production authority-sensitive capabilities remain disabled until their authenticator, trusted confirmation, and cryptographic lifecycle protocols are specified, implemented, and tested.

## Branch and Leap operating rules

1. Maintain exactly one active Leap at a time.
2. Inspect status, branches, tags, remotes, stashes, and worktrees before changes. Preserve uncertain work.
3. Create each Leap branch from the latest clean, locally verified `main`.
4. Keep each Leap bounded to its charter; move discoveries outside scope into the backlog.
5. Update the charter, project status, register, and handoff as evidence changes.
6. Run relevant builds, tests, static/security checks, and traceability checks; record commands, environment, results, and limitations.
7. Commit completed verified slices; locally merge the Leap; run post-merge verification; preserve local recovery refs; then clean the completed branch.
8. Never delete uncertain work, backups, the historical SHA-1 archive, or the quarantined upstream source.

## Immediate next action

LEAP-004.1–004.4 are complete and committed at `acf2d36`: event/task gap inventory, typed event/task contracts, transition rules, and ADR-0006/0007 define process-local idempotency, audit, deadlines, cancellation, and unknown outcomes. Implement the CPU-first domain library and deterministic tests next. Keep durable persistence and all external side effects disabled.


## Completed Leap — LEAP-003

**LEAP-003 — G3 Memory Semantics & Epistemic Provenance (CLOSED)**

Charter: `engineering/LEAP-003-CHARTER.md`.
Branch: `leap/003-g3-memory-semantics-epistemic-provenance`, created from clean local `main` at `69f026f`.
Objective: implement typed memory records, explicit provenance and epistemic status, temporal validity, contradiction/correction/retraction lineage, and owner-controlled retention semantics. The first slice is a pure CPU-first domain model; persistence and sensitive-data ingestion remain deferred until append-only deletion/erasure constraints are resolved.
