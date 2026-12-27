# Phase Governance & Progress Control Standard

## 1. Purpose
Keep every phase moving toward the complete Sovereign objective while preventing scope expansion, tunnel vision, subsystem fixation, endless research, and premature closure.

## 2. Mandatory phase charter
Before work begins, publish the objective and connection to founding requirements; in-scope work and explicit exclusions; deliverables and accountable owner; dependencies, risks, and assumptions; timebox and compute/storage/network budget; acceptance and exit criteria; required tests and self-review evidence; and deferral/escalation rules. No active phase proceeds without a charter.

## 3. Execution controls
- Break work into bounded, reviewable slices.
- Maintain a visible backlog with priority and dependency links.
- Reserve time for integration and verification, not only implementation.
- Track elapsed time, budget consumption, blockers, and remaining exit criteria.
- Stop polishing qualified components when higher-priority critical-path work is blocked.
- Do not repeat a failed approach without root-cause analysis and a changed hypothesis.
- Do not silently drop, weaken, or reinterpret requirements.

## 4. Discovery triage
- Critical: affects safety, correctness, data integrity, or current acceptance; pause affected work and resolve.
- Architectural: could materially improve the system; open a bounded review and ADR.
- Future opportunity: valuable but not blocking; record in the opportunity backlog.
- Out of scope: do not pursue in the active phase without change approval.

## 5. Progress and alignment reviews
At each checkpoint evaluate founding-vision alignment; requirements coverage; verified functional capability; architecture conformance and platform independence; security, privacy, governance, and moral safeguards; build/test integrity; integration readiness and critical path; scope, schedule, and resource health; blind spots, alternatives, and unresolved assumptions.

Use evidence-based status: GREEN (verified on plan), AMBER (risk/variance with recovery plan), RED (exit criteria or safety compromised). Status is never inferred from optimism.

## 6. Scope change control
Any material scope change requires a written change request: reason, benefit, cost, risk, affected requirements, schedule impact, alternatives, and decision authority. Owner approval is required for changes to foundational scope, authority, or protected principles. Implementation details may be decided by the architecture authority within the approved charter.

## 7. Bounded investigation
Timebox research. At the timebox end, decide: implement, run a narrowly defined follow-up, defer, redesign, or close as unsupported. Record evidence and uncertainty. No open-ended investigation remains invisible in the active phase.

## 8. Phase exit and transition
A phase closes only when deliverables exist and receive documented project self-review; acceptance tests pass or explicit exceptions are owner-approved; documentation and traceability are updated; applicable security and architecture checks are complete; known defects and deferred items are transferred with priority; reproducible evidence and commit identifiers are recorded; and next phase dependencies and charter are ready. Independent review is not a project requirement under the owner decision recorded in `engineering/PROJECT-GOVERNANCE-DECISION-2026-12-26.md`.

A failed exit does not automatically justify restarting the entire phase; isolate failing criteria and apply a corrective plan.

## 9. Anti-tunnel-vision mechanism
At every phase gate, the project self-review must challenge assumptions, inspect whole-system consequences, compare at least one viable alternative for major design choices, and identify neglected requirements. Findings are recorded even when no change is made. This is a documented self-review, not an independent review.

## 10. Project-level progress measure
Progress is measured by verified requirements and integrated capabilities, weighted by criticality and dependencies—not lines of code, commits, documents, or raw activity. Report completed capability and remaining risk. A local milestone cannot redefine the global objective.
