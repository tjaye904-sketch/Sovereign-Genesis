# Sovereign Genesis — Engineering Handoff

**Handoff state:** LEAP-001 G2 design baseline accepted by owner on 2026-12-26; independent security review waived as a G2 prerequisite and accurately recorded as not performed. Documentation/build acceptance checks pass; closure integration and post-merge verification remain; LEAP-000 is closed.\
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

The owner has authorized the next Leap and sequential continuation through subsequent Leaps after each preceding Leap satisfies its own charter and closure gates. Exactly one Leap remains active at a time. No Leap may skip its dependency gates, required verification, merge, or remote synchronization. Independent review applies only where the owner or a specific charter requires it; the owner waived it as a G2 prerequisite for LEAP-001 on 2026-12-26.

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

- Canonical repository uses SHA-256. GitHub PR #1 merged LEAP-001 design to main at `4963cbbc6df8dc7ac8a594ea1dee058ca89e99414c924f6a98a1e0c3987e5616`; local/remote main was fetched and ancestry-verified on 2026-12-26.
- All six original SHA-1 commits were translated with exact commit metadata, ancestry, messages, and committed tree contents preserved. The complete mapping is in `engineering/GIT-OBJECT-FORMAT-MIGRATION.md`.
- `git fsck --full`, a clean Release build, and CTest 3/3 passed on the translated history.
- The original SHA-1 checkout is preserved at `../sovereign-intelligence-sha1-archive-2026-12-25`. Do not modify or delete it as part of routine development.
- LEAP-000 is closed. Its merged branch has been deleted locally and remotely. LEAP-001 G2 design acceptance criteria are satisfied on the feature branch; closure integration and post-merge verification remain. Independent review is not a required G2 gate under the owner waiver dated 2026-12-26.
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

LEAP-001 design artifacts cover 18 logical components with per-component ownership/interface/state/failure/resource/test contracts, 9 trust zones, 8 data flows, 14 protected assets, 12 actor classes, 26 threat scenarios, and 46 proposed contract cases. GitHub PR #1 merged this design snapshot into main at `4963cbbc6df8dc7ac8a594ea1dee058ca89e99414c924f6a98a1e0c3987e5616`; its parents are the recorded LEAP-000 main baseline and LEAP-001 design checkpoint. The local repository fetched origin/main and origin/LEAP-001. PR #1 integrated the original design snapshot into main; the current feature branch contains the owner-decision and G2 closure corrections described in `engineering/LEAP-001-CLOSURE-RECORD.md`; those corrections require a separate integration path before LEAP-001 can be marked fully closed. The owner changed the canonical GitHub repository to private. The architecture explicitly isolates untrusted model/plugin/parser/connector workers, keeps code execution owner-granted, makes internet research read-only by default, and preserves the distinction between state awareness and owner intent. A first internal challenge pass corrected the action-receipt flow so cognition never receives the authorization receipt. No independent review has been completed. The owner explicitly waived independent security review as a G2 acceptance/closure prerequisite on 2026-12-26; this is an accepted process risk, not a claim of review. On 2026-12-26, the owner explicitly approved D1=B (portable offline owner root plus device-bound keys), D2=B (passkey/security-key primary), D3=B (hardware-backed keys with protected software fallback), and D4=D (hybrid hardware plus owner-held offline audit checkpoints). These selections are documented in `engineering/G2-OWNER-DECISIONS.md`; cryptographic protocol details and lifecycle design remain subject to bounded ADRs, owner decisions where needed, and focused verification. The G2 design baseline and 46-case test plan are owner-accepted. No production code or live system configuration is in scope for this Leap. The owner waiver is a process-risk acceptance, not a claim of independent review or production security.

## Next action

Next: integrate the G2 closure changes to `main`, verify the merged tree and remote synchronization, then open the next G3 Leap from that verified baseline. The G2 design baseline and contract-test plan are owner-accepted; the 46 cases remain unimplemented test specifications. Do not claim independent review; retain the documented process risk and deferred protocol ADRs.


## Git object-format migration record — 2026-12-25

The takeover notes above describe the earlier state of the BCD SSH environment and are historical. Current verified state supersedes those details: SSH authentication to `github.com` succeeds from BCD; `origin` points to `git@github.com:tjaye904-sketch/Sovereign-Genesis.git`; the remote is SHA-256; all six source commits were translated; the translated main was pushed and verified; the merged Leap branch was then deleted. See `engineering/GIT-OBJECT-FORMAT-MIGRATION.md` for exact evidence and commit mapping.
