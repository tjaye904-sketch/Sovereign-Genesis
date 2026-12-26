# LEAP-000 Charter — Genesis Repository Governance & Baseline

**Status:** ACTIVE — initial root commit created; main locally integrated and verified at 8844564; remote synchronization pending\
**Branch:** leap/000-governance-and-baseline\
**Starting baseline:** Unborn main; no parent commit existed when this Genesis repository was initialized. This is the one-time documented repository-bootstrap exception.\
**Historical source baseline:** 52e9efeb5063db34a37181d4276834d6f53908d1\
**Host:** Dell5560, Fedora Linux 45\
**Owner:** Project owner\
**Implementation lead:** Coordinated Sovereign engineering agent; successor assumes full responsibility on takeover.

## 1. Objective

Establish a recoverable, documented, cross-agent engineering baseline for Sovereign Genesis and align its foundational architecture with the owner's approved direction: Sovereign as the primary bootable operating environment; Sovereign-owned owner identity and sign-in; first-class desktop and headless server profiles; a secure Device Fabric; and a polished, persistent, recognizable, nonintrusive Presence & Experience Layer.

This Leap creates governance and architecture requirements. It does not claim those product capabilities are implemented.

## 2. Scope

- Preserve inherited Genesis code, documentation, and the quarantined historical source import.
- Establish and verify repository, commit, branch, worktree, Leap, session-start reporting, and stale-branch governance.
- Establish cross-agent continuity and mandatory takeover of unfinished work on the same branch.
- Require documentation updates at branch opening, during material decisions, and at branch closure.
- Record the primary-OS, owner identity, desktop/server, Device Fabric, and Presence decisions in constitutions, architecture, requirements, README, and handoff.
- Produce an evidence-based whole-project development and completion report.
- Verify the inherited native cognitive-substrate build and tests on the target host.

## 3. Explicit exclusions

- Implementing the complete reasoning engine, memory architecture, governance executor, native GUI, avatar, Presence runtime, owner authentication system, bootable OS, Device Fabric, or server federation.
- Migrating historical implementation into Genesis or modifying the preserved implementation/upstream source tree.
- Creating or publishing a GitHub repository, choosing a public repository name, or pushing project contents before the intended Genesis remote and authentication context are established.
- Starting another Leap or creating parallel implementation branches.

## 4. Required parts

| Part | Scope | Status | Evidence |
|---|---|---|---|
| 000.1 | Preserve inherited baseline and establish repository state | COMPLETE | Pre-change recovery archive; historical source commit and clone lineage recorded |
| 000.2 | Repository, Leap, commit, worktree, and cross-agent governance | COMPLETE | docs/governance policies and takeover checklist |
| 000.3 | Align foundational architecture with primary OS, owner identity, desktop/server profiles, Device Fabric, and Presence | COMPLETE | Constitutions, canonical architecture, requirements registry, README |
| 000.4 | Session-start project report and fresh verification | COMPLETE | engineering/PROJECT-STATUS.md; clean Release build and 3/3 CTest pass |
| 000.5 | Final diff/security review, author/remote configuration, initial commit, main integration, and post-merge verification | IN PROGRESS | Local author identity configured; intended Genesis remote and SSH authentication pending/authentication |

## 5. Acceptance criteria

- All inherited work is preserved; historical implementation/upstream remains unchanged.
- Exactly one active Leap is registered and its branch is the current work branch.
- Branch opening, takeover, documentation closeout, commit, merge, remote synchronization, and cleanup rules are documented.
- Every incoming AI environment is required to read the handoff and governing records, inspect repository state, and inherit the active Leap rather than duplicate it.
- Approved primary-OS, owner identity, desktop/server, Device Fabric, and Presence requirements are traceable in architecture and requirements documents.
- Session-start project status reports completed, partial, planned, blocked, verification, repository health, and a reproducible completion percentage.
- A clean Release configure/build and all applicable CTest tests pass.
- Diff whitespace checks and high-confidence secret scans pass; project-owned documentation does not expose local user paths.
- Final commit is made only after all branch documentation and acceptance evidence are complete.
- LEAP-000 is merged into main; integrated main is reverified; the correct Genesis remote is synchronized; the branch/worktree is cleaned only after preservation is proven.
- No next Leap begins until all closure criteria pass.

## 6. Verification plan and current evidence

- Configure: cmake -S . -B /tmp/sovereign-genesis-leap000-verify -G Ninja -DCMAKE_BUILD_TYPE=Release — PASS.
- Build: cmake --build /tmp/sovereign-genesis-leap000-verify --parallel 10 — PASS.
- Tests: ctest --test-dir /tmp/sovereign-genesis-leap000-verify --output-on-failure — PASS, 3/3.
- Whitespace: git diff --check — PASS.
- High-confidence private-key/token scan — no matches.
- Project-owned documentation local-path scan — no matches.
- Repository state, worktrees, stashes, remotes, and branch status inspected.

## 7. Risks and blockers

- Initial root commit 57871c6245412036e1b24afae12ddbf26bc63a01 exists; main locally integrated and verified at 884456448836e3bfb9fb7df97bc0593895e3e3cd; no remote is configured; local Git author identity is configured.
- The authenticated GitHub account is known, but no accessible repositories were returned by the connector. The BCD shell SSH-agent socket has no identities; the previously used key files are absent from the current home; HTTPS Git authentication failed.
- The historical source clone remote is the original Sovereign OS repository and is not the Genesis remote. Genesis remains a distinct repository identity; do not repurpose or overwrite the historical remote. The imported source has an MIT license; the license for the new Genesis project remains an owner decision before public release.
- G3 cognitive-substrate slice 1 remains subject to independent review and its own implementation acceptance gates; LEAP-000 does not close those G3 requirements.

## 8. Closure procedure

Refresh HANDOFF.md, engineering/PROJECT-STATUS.md, engineering/LEAP-REGISTER.md, and all affected architecture/requirements records with actual results. Review the full staged diff and exclusions. Resolve author identity and the intended Genesis remote. Create the final LEAP-000 commit, merge to main, run post-merge verification, synchronize the intended remote, and only then mark the Leap CLOSED and remove its branch/worktree. Preserve this branch if any closure gate remains blocked.
