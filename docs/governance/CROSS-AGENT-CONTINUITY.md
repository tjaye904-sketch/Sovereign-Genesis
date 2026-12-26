# Cross-Agent Continuity & Branch Takeover Policy

## 1. One engineering operation

All AI models, agent environments, and human contributors operate as one coordinated engineering team against one authoritative repository state. Different models do not create different project authorities. All must preserve the original mission, scope, architecture, decisions, constraints, and owner authority.

## 2. Mandatory orientation

Before work, every agent reads `HANDOFF.md`, the foundational and moral constitutions, canonical architecture, requirements registry, active Leap charter, Leap register, repository governance, and relevant implementation/verification records. It then inspects Git status, branch, HEAD, remotes, stashes, worktrees, and recovery state. An agent must verify repository facts rather than rely solely on prior conversation summaries.

## 3. Inheriting unfinished work

If an agent stops mid-Leap before the work is committed and integrated, the next agent assumes ownership of the unfinished task. It must:

1. Locate and preserve the existing branch/worktree and all staged, unstaged, untracked, ignored, stashed, and committed work.
2. Read the handoff and all relevant architecture, code, tests, and documents.
3. Reconstruct the exact state: baseline/current commits, completed parts, incomplete parts, decisions, test evidence, risks, and blockers.
4. Record the takeover in the handoff and Leap records, preserving contributor attribution where known.
5. Adopt the existing implementation context and resume from where the previous agent stopped, as though continuing one uninterrupted engineering task.
6. Complete the original scope; do not create a new branch or duplicate implementation for the same Leap.
7. Run and record appropriate tests and reviews, update all relevant documentation, and close/integrate the same branch under normal governance.

The history may identify different contributors, but engineering responsibility transfers completely. The successor must not merely review and leave the work unfinished.

## 4. Unsafe or ambiguous state

If the existing worktree is inaccessible, corrupted, conflicting, or unsafe to resume, stop destructive operations. Preserve all recoverable state, document the exact blocker and recovery evidence, and obtain an explicit recovery path. Do not silently abandon or recreate the work.

## 5. Drift prevention

No agent may independently redefine project goals, change protected principles, weaken requirements, or silently expand scope. Material architectural decisions are recorded as ADRs and approved at the required authority level. Handoffs distinguish implemented, tested, independently reviewed, integrated, planned, and blocked work.
