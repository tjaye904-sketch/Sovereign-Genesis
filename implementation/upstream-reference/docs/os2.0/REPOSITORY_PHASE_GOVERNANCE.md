# Repository phase governance

**Effective: 2026-12-22.** This document defines the authoritative repository/worktree boundaries for the three Sovereign development phases. It is the current source of truth for where work belongs. It does not authorize host activation, sensor capture, remote publication, or destructive cleanup.

## Phase A — L144: first Dell migration lineage (preserve)

- Worktree: $HOME/nix-sovereign-os/sovereign-os
- Branch at confirmation: leap/L144-owner-presence-greeting
- HEAD at confirmation: e66debc3b658d0d3126a598231510a6323c1ce70
- Role: original Sovereign OS worktree and historical record of the first Dell migration.
- Policy: preserve its branch, commits, worktree registration, evidence, and remaining phase-specific artifacts. Do not repurpose it as the active L147 checkout. Do not remove or relocate it as part of ordinary cleanup.

## Phase B — L147: second Dell migration and current primary development baseline

- Worktree: $HOME/nix-sovereign-os/sovereign-os-merge-l147
- Branch: main
- HEAD at confirmation: 9541d38b8513d391fe2ccf11e96787a49bb708c8
- Role: canonical active development checkout and baseline for completing the second Dell migration, deployment readiness, and operational acceptance.
- Policy: new current product implementation and deployment-readiness documentation belong here. Keep the exact path stable because live services, candidate packages, scripts, and system configuration may refer to it. The worktree is linked to the same Git common directory as L144; it is not an independent clone. Never copy/delete its .git file or manipulate shared worktree metadata manually.
- Publication: local commits only unless the Owner separately authorizes a remote push. Host generation switch/reboot and privileged system changes remain separate explicit deployment actions.

## Phase C — future independent Sovereign distribution

- Baseline: create a **new, separate Git worktree or repository** when the independent dual-boot / AI-native distribution architecture workstream is deliberately opened.
- Role: the next architectural phase, in which Sovereign Intelligence is the native operations and interaction layer and operating systems are interchangeable infrastructure.
- Policy: do not prematurely repurpose L144 or L147, and do not mix distribution bring-up with the L147 Dell closeout. At phase opening, record the selected base commit, repository/worktree path, branch name, architecture decision, and migration/import plan. Preserve the L144 and L147 histories as predecessors.

## Intermediate L145/L146 worktrees and preservation

L145 and L146 are intermediate development branches whose committed histories are already ancestors of current L147 main:

- /tmp/sovereign-l145-capability-inventory — branch leap/L145-model-observability, HEAD 59997d9093722785e988f3e28654b949e6495928.
- /tmp/sovereign-l146-audit-health-observability — branch leap/L146-local-core-architecture, HEAD ab5e85089636e28781ebccce95cbff2f5067ca00.

At the time of inspection, L145 contained untracked CMake/Ninja build outputs. L146 had uncommitted edits to eight documentation/manifest files; these were reviewed with git diff --check and preserved in branch-only commit 389716c5a1f86644b47f0a928d0ecbf62f38a61d (docs(l146): preserve final Presence qualification evidence). That documentation commit remains on the L146 branch and was intentionally not merged into L147 because it records a historical L146 snapshot. The L145 generated outputs remain untouched. Inspect, archive, and reconcile any remaining unique work before considering removal of temporary worktrees. No removal is part of this policy.

## Safety and change-control rules

1. Preserve phase identity, branch refs, commit ancestry, and worktree registrations. These paths are linked worktrees sharing Git metadata; use Git worktree operations, never filesystem-level .git manipulation.
2. Before integrating any branch or artifact, inspect its full diff, status, ancestry, and generated/untracked content. Do not infer that matching directory names imply file-level parity.
3. Do not copy stale build directories between phases. Rebuild from the exact target source tree in the approved isolated environment; retain old build outputs only as historical evidence when needed.
4. Keep runtime data, credentials, encrypted backups, Nix store roots, and user-private directories outside repository cleanup.
5. Update this document and the current L147 README, status, handoff, and manifest when phase ownership changes. Commit coherent documentation updates on L147.
6. No remote push, NixOS switch, reboot, privileged host mutation, camera/microphone/biometric capture, Owner enrollment, or production activation is implied by repository-phase approval.

## Confirmation snapshot

The L144 and L147 worktrees were both clean at the initial phase review. L147 was on local main, 271 commits ahead of origin/main, with an unrelated untracked Obsidian vault directory soverein-osL147/. Preserve that directory until its ownership and contents are explicitly classified. The L144-only generated build directories and KDevelop metadata also remain in L144; do not migrate those into L147.

The four L144 deployment commits have exact patch-id equivalents in L147: 7c13e1cd → 4897137c, 8e405cbd → ae3599d7, 90d5b3b2 → 8e9db9ab, and e66debc3 → 7890c4b7. Keep the original L144 commits as historical lineage; do not replay them a second time.
