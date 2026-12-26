# Active Leap Takeover Checklist

An open Leap branch found at session start is presumed to be the active unfinished Leap. Complete this checklist before implementation resumes.

- [ ] Confirm repository root, active branch, HEAD, and starting baseline.
- [ ] Inspect all worktrees, staged/unstaged/untracked/ignored files, stashes, remotes, and unmerged commits.
- [ ] Read `HANDOFF.md`, Leap charter/register, architecture, requirements, and prior verification evidence.
- [ ] Review the actual code diff and tests; do not assume prior claims are correct without evidence.
- [ ] Record takeover agent/environment and timestamp where known.
- [ ] Record inherited completed work, incomplete work, risks, blockers, and remaining acceptance criteria.
- [ ] Preserve existing work and continue the same branch/worktree.
- [ ] Finish the original Leap scope without duplicating it on another branch.
- [ ] Run required tests and documented project self-review; record exact commands and results. Independent review is not required.
- [ ] Update handoff, Leap register, status, architecture, requirements, implementation records, and verification documents as applicable.
- [ ] Commit, merge to main, verify integrated main, synchronize remote, and clean up only after preservation is proven.

If the branch cannot safely be resumed, stop and document/preserve the blocker; do not silently create a replacement branch.
