# Sovereign Repository Governance Policy

## 1. Authority and source of truth

The Git repository's approved constitution, architecture, requirements registry, ADRs, Leap register, handoff, and verified commit history define the authoritative project state. Conversation history and an individual AI model's memory are useful context, but cannot override repository evidence or approved design.

`main` is the sole authoritative integration branch. It must represent a coherent, verified, documented, recoverable project state. No agent may silently redefine Sovereign's mission, scope, owner authority, or protected principles.

## 2. Main-branch invariant

- New work starts only from the latest verified, synchronized, clean `main`.
- A completed Leap returns to `main` through a verified merge.
- No new Leap starts until the previous Leap is merged, main is re-verified, and its worktree is clean.
- Direct commits to `main` are prohibited during ordinary development. Initial repository bootstrap is a documented one-time exception only if no committed main exists.
- Force pushes and unreviewed history rewriting are prohibited.

## 3. One Leap, one branch

Each Leap receives one dedicated branch named `leap/NNN-short-description`, created from `main`. All parts of the Leap are completed on that branch. Parallel branches for the same Leap or unrelated simultaneous Leaps are prohibited. Any exception requires explicit owner approval, a written reason, dependency plan, and integration order.

## 4. Commit discipline

A branch is not ready to commit merely because code compiles. Before the final Leap commit:

1. Complete all required implementation parts.
2. Run the tests and reviews specified by the Leap charter.
3. Update the handoff, Leap register, requirements, architecture, implementation records, and verification evidence as applicable.
4. Review the complete diff, including untracked files and generated artifacts.
5. Confirm no secrets, credentials, private memory, host-specific secrets, or unrelated outputs are included.
6. Record exact test commands and results, known limitations, and deferred work.
7. Confirm Git identity and remote configuration; do not invent author identity or remote URLs.

Use descriptive conventional commit messages, e.g. `feat(core): add cognitive state boundary`, `fix(memory): reject invalid revision`, `docs(governance): define Leap lifecycle`. Prefer small, meaningful commits for independently verified units; create a final closure commit after documentation and acceptance gates are satisfied.

## 5. Integration and cleanup

Merge only after the Leap branch passes its own acceptance criteria. Verify the merged `main`, run relevant regression tests, push/synchronize the remote, then remove the completed Leap worktree and branch only after confirming its changes are preserved in main and remote. A successful Git merge alone is not proof of completion.

## 6. Preservation-first operations

Before reset, clean, rebase, branch deletion, worktree removal, or other destructive operations, inspect tracked, untracked, ignored, staged, stashed, and committed state. Preserve uncertain work first. Never use `git reset --hard`, `git clean -fd`, force deletion, or force push as routine housekeeping. If state is ambiguous, stop and audit.

## 7. Repository health

At every session start and Leap closure, inspect branch, HEAD, status, remotes, upstream tracking, all worktrees, stashes, unmerged commits, ignored/generated files, and recovery references. Every active branch/worktree must have a registered Leap, purpose, current handoff, and accountable continuation. Stale branches are flagged for review, never automatically deleted.
