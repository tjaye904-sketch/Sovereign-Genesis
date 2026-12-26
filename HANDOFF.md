# Sovereign Genesis — Engineering Handoff

**Handoff state:** LEAP-001 ACTIVE; branch opened from clean, synchronized SHA-256 main; LEAP-000 remains closed.\
**Updated:** 2026-12-26 local / 2026-12-26 UTC\
**Repository:** `$HOME/Projects/sovereign-intelligence`\
**Host:** Dell5560, Fedora Linux 45\
**Current checkout:** `leap/001-architecture-contracts-threat-model`\
**Active Leap branch:** `leap/001-architecture-contracts-threat-model`\
**Branch baseline:** `9314e6c3d13367063af9e262576a44227eda24c51aa078cc86a670486cc6c207` (clean synchronized `main`)\
**Preserved SHA-1 source tip:** `ed4001e465c3cdbdf85be30e97d6dd7f3b08efef`\
**Canonical remote:** `git@github.com:tjaye904-sketch/Sovereign-Genesis.git` (SHA-256)\
**Historical source baseline:** `52e9efeb5063db34a37181d4276834d6f53908d1`

## Mission — authoritative direction

Sovereign is intended to become an independent, bootable, AI-native operating environment. Sovereign Intelligence is the native intelligence, operations, and interaction layer; Linux and other operating systems are replaceable infrastructure substrates, not Sovereign's identity. The intended product is ultimately the primary OS with its own owner sign-in, while supporting safe dual-boot adoption and desktop, server, and federated device deployments.

The founding intelligence pillars are Reasoning, Memory, Curiosity, Governance, and Awareness. The system may describe the owner's state; it may never define the owner's intent. Intelligence and operational authority remain separate. Owner approval is required for sensitive actions, protected policy changes, and consequential device operations.

Sovereign must have a polished native GUI and persistent, recognizable, nonintrusive Presence. Desktop and server are first-class deployment profiles of the same intelligence architecture. A Device Fabric coordinates trusted devices using device identity, quarantine, capability grants, and explicit authorization. Local operation must remain useful without a mandatory remote server or cloud model.

## Current Leap — LEAP-001

**LEAP-001 — Architecture Contracts & Threat Model**

Branch: `leap/001-architecture-contracts-threat-model`
Baseline: recorded in `engineering/LEAP-001-CHARTER.md`.
Objective: deliver G2 component contracts, trust/data-flow contracts, authority matrix, threat model, resource and boot lifecycle, interface semantics, and contract test plan before expanding G3 implementation.

The owner has authorized the next Leap and sequential continuation through subsequent Leaps after each preceding Leap satisfies its own charter and closure gates. Exactly one Leap remains active at a time. No Leap may skip its dependency gates, independent review, verification, merge, or remote synchronization.

### Branch-start state

- `main` was clean and synchronized at the recorded charter baseline; exactly one worktree existed; no stashes or other local branches were present.
- A fresh out-of-tree Release configure/build and CTest passed 3/3 before branch creation.
- Original SHA-1 history is preserved separately at `../sovereign-intelligence-sha1-archive-2026-12-25`; canonical repository uses SHA-256.
- Current target host is Dell5560 / Fedora Linux 45, Intel i9-11950H, 16 logical CPUs, 64 GiB RAM, approximately 985 GB free on the home volume at session start.
- The existing G3 cognitive store is present and builds/tests, but its public API currently provides persistence only; no identity proof, authority context, consent grant, policy engine, executor, or authenticated audit trust anchor is implemented in Genesis.
- Historical upstream remains quarantined. `implementation/CONSTITUTIONAL-ENFORCEMENT-REVIEW.md` documents caller-supplied role and consent weaknesses in recovered code; these inform the G2 threat model.

## Existing implementation state at LEAP-001 start

- Genesis-native cognitive substrate exists under `core/cognitive_substrate/`.
- Current Release/Ninja build succeeds on Dell5560/Fedora 45.
- Fresh CTest run: 3/3 tests passed.
- Existing verification record reports 20 repeated CTest cycles and a GCC `-fanalyzer` build/test pass; these are recorded historical evidence, not rerun in this session.
- The substrate provides persistent system identity, versioned JSON cognitive state, and provenance-bearing append-only event journal with SQLite/OpenSSL.
- It does not yet provide a complete reasoning engine, authenticated provenance, full memory semantics, action authorization/execution, at-rest database encryption, or cross-platform qualification.
- `implementation/upstream/` preserves 689 historical files from commit `52e9efeb5063db34a37181d4276834d6f53908d1`; it remains quarantined and is not automatically accepted as Genesis implementation.

## Repository and project status

- Canonical repository uses SHA-256 and is synchronized to the verified GitHub remote.
- All six original SHA-1 commits were translated with exact commit metadata, ancestry, messages, and committed tree contents preserved. The complete mapping is in `engineering/GIT-OBJECT-FORMAT-MIGRATION.md`.
- `git fsck --full`, a clean Release build, and CTest 3/3 passed on the translated history.
- The original SHA-1 checkout is preserved at `../sovereign-intelligence-sha1-archive-2026-12-25`. Do not modify or delete it as part of routine development.
- LEAP-000 is closed. Its merged branch has been deleted locally and remotely. LEAP-001 is the only active Leap.
- G3 cognitive-substrate slice 1 remains subject to its own independent review and implementation acceptance gates; LEAP-000 closure does not close G3 requirements.

## Work rules for every agent

1. Read this handoff, the founding constitution, canonical architecture, requirements registry, active Leap charter, and governance policies before acting.
2. Inspect Git branch, commit, status, remotes, stashes, and all worktrees before changing files.
3. If an active Leap branch exists, inherit and finish it. Do not create a duplicate branch for the same work.
4. Every Leap has one dedicated branch created from the latest verified clean `main`; all parts of that Leap stay on that branch unless an approved exception is recorded.
5. Update handoff and relevant documentation at branch start, during material changes, and at branch closure.
6. A Leap is complete only after all required parts, tests, reviews, documentation, and acceptance criteria pass; then commit, merge to main, verify main, synchronize the remote, and clean up.
7. If interrupted, the next agent assumes the unfinished task as its own, reviews code and docs, resumes the same branch/worktree, records takeover and contribution history, and completes it. Preserve all inherited work.
8. Do not silently expand scope, redefine the mission, weaken requirements, or change protected owner authority.
9. Never destroy, reset, clean, or delete uncertain work. Preserve and investigate first.

## Current LEAP-001 progress

The charter and branch are established. The first verified documentation checkpoint is committed locally as `9c222dddfbef51b18b577f65317c82d15c1c02bec430d1dcda0bc3ac5e4a7de5` (`docs(architecture): draft G2 contracts and threat model`); the worktree is clean. Draft artifacts now cover 18 logical components with per-component ownership/interface/state/failure/resource/test contracts, 9 trust zones, 8 data flows, 14 protected assets, 12 actor classes, 26 threat scenarios, and 46 proposed contract cases. The architecture explicitly isolates untrusted model/plugin/parser/connector workers, keeps code execution owner-granted, makes internet research read-only by default, and preserves the distinction between state awareness and owner intent. A first internal challenge pass corrected the action-receipt flow so cognition never receives the authorization receipt. Separate Codex and Claude review attempts through the connected RDexec host both failed to start (`PROCESS_ERROR`); independent review remains an open gate. Owner-only identity/trust-anchor choices are captured in `engineering/G2-OWNER-DECISIONS.md` and are not assumed. The GitHub API currently reports the canonical repository visibility as public. No LEAP-001 branch or draft content has been pushed; confirm whether public visibility is intentional before remote publication. No production code or live system configuration is in scope for this Leap.

## Next action

Resolve owner decisions D1–D4, obtain the required independent challenge review, resolve critical/high findings, and then obtain G2 phase-gate acceptance. Confirm repository visibility before pushing any LEAP-001 content. Do not close LEAP-001 on self-review alone.


## Git object-format migration record — 2026-12-25

The takeover notes above describe the earlier state of the BCD SSH environment and are historical. Current verified state supersedes those details: SSH authentication to `github.com` succeeds from BCD; `origin` points to `git@github.com:tjaye904-sketch/Sovereign-Genesis.git`; the remote is SHA-256; all six source commits were translated; the translated main was pushed and verified; the merged Leap branch was then deleted. See `engineering/GIT-OBJECT-FORMAT-MIGRATION.md` for exact evidence and commit mapping.
