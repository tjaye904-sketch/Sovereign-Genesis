# Sovereign Genesis Leap Register

This register is the authoritative index of Leap lifecycle state. A Leap is a bounded, coherent outcome decomposed into parts whose verified completion collectively satisfies the Leap acceptance criteria.

## Active Leap

| ID | Name | Branch | Baseline | Status | Closure gate |
|---|---|---|---|---|---|
| LEAP-000 | Genesis Repository Governance & Baseline | `leap/000-governance-and-baseline` | Unborn `main`; root commit 57871c6 | ACTIVE | Governance and architecture docs complete; project status recorded; tests/review pass; initial commit created; merge to main verified |

## Leap lifecycle rules

- Exactly one active Leap at a time; no parallel or overlapping Leaps without explicit owner-approved exception.
- Each Leap has exactly one dedicated branch, created from the latest verified, clean, synchronized `main`.
- All required parts belong to their parent Leap and are completed on its branch.
- Every part has a scope, dependencies, owner, acceptance criteria, verification evidence, and completion status.
- New work discovered outside the approved Leap is recorded for a later Leap; it does not silently expand the active scope.
- A Leap is not complete until every required part is integrated and verified, all relevant documents are updated, the final commit exists, and the branch is merged into `main`.
- After merge, verify `main`, synchronize the remote, clean the worktree, and only then authorize the next Leap.
- An open Leap branch found by an incoming agent is presumed to be the active unfinished Leap and must be inherited and completed before new work starts.
- Multiple or conflicting open Leap branches trigger an audit and preservation exercise; do not guess, abandon, duplicate, or delete.

## Completed Leaps

None yet. The repository has not received its initial commit.

## Planned roadmap alignment

The active LEAP-000 charter is engineering/LEAP-000-CHARTER.md. The existing G0–G9 Genesis roadmap remains the high-level capability roadmap. Each approved roadmap milestone is delivered as a Leap with its own branch and decomposed parts. LEAP-000 is a one-time repository bootstrap/governance Leap required to establish the delivery controls before the numbered capability Leaps proceed.


### LEAP-000 required parts

| Part | Scope | Status | Evidence / exit condition |
|---|---|---|---|
| 000.1 | Preserve inherited baseline and establish repository state | COMPLETE | Pre-change recovery archive and verified historical source baseline recorded |
| 000.2 | Repository, Leap, commit, worktree, and cross-agent governance | COMPLETE | Governance policies and checklists in docs/governance/ |
| 000.3 | Align founding architecture with primary OS, owner identity, desktop/server profiles, Device Fabric, and Presence | COMPLETE | Foundational constitution, owner relationship, canonical architecture, requirements registry |
| 000.4 | Session-start project status and evidence refresh | COMPLETE | engineering/PROJECT-STATUS.md; Release build and 3/3 CTest pass in this session |
| 000.5 | Final review, initial commit, main integration, remote synchronization, and post-merge verification | IN PROGRESS | Initial commit exists; main locally verified; remote sync and branch cleanup remain |

### LEAP-000 acceptance criteria

- The inherited source and working files are preserved; no historical source is overwritten.
- Governance defines one active Leap branch, takeover continuity, documentation-first/documentation-closeout, and main-branch return.
- The architecture explicitly defines primary-OS direction, owner identity, first-class desktop/server profiles, Device Fabric, and persistent nonintrusive Presence.
- Requirements and project status distinguish planned/design work from implemented and verified work.
- Release build and all applicable CTest tests pass.
- Complete diff and secret/artifact review pass.
- Initial commit is made only after all closure documentation and tests are complete.
- Integrated main is verified and synchronized; no next Leap begins until closure.
