# Leap-Based Engineering & Delivery Policy

## 1. Definition

A Leap is a bounded, coherent milestone or capability with an explicit outcome and measurable acceptance criteria. Each Leap is decomposed into smaller parts (work packages/tasks). The parts collectively deliver the complete Leap; disconnected tasks and partial milestones must not be represented as complete.

## 2. Required Leap charter

Every Leap records: identifier and name; objective and link to the Sovereign mission; starting main commit; dedicated branch; scope and exclusions; requirements and architecture traceability; parts and dependencies; risks and resource budgets; owner/reviewer; acceptance criteria; test and verification plan; documentation obligations; and closure conditions.

Every part records its purpose, scope, dependencies, expected artifacts, verification criteria, status, and contribution to the parent Leap.

## 3. Delivery lifecycle

1. Verify `main` is current, clean, committed, and synchronized.
2. Create the dedicated Leap branch from that exact main commit.
3. Update `HANDOFF.md`, the Leap register, and relevant project documentation to record the branch opening, scope, baseline, planned parts, constraints, and acceptance criteria before implementation.
4. Implement all parts on the Leap branch; keep documentation accurate as decisions or implementation change.
5. Verify each part and record evidence.
6. At Leap closure, update all relevant documents with actual work, test results, review findings, deviations, known defects, and remaining work.
7. Confirm all required parts and Leap acceptance criteria pass.
8. Commit the completed work, merge to main, verify integrated main, synchronize the remote, and clean up the branch/worktree.
9. Only then begin the next Leap from clean main.

## 4. Completion hierarchy

A task is complete when its implementation and verification are complete. A part is complete when all its tasks are integrated and documented. A Leap is complete only when all required parts are complete, integrated, documented, and verified against the Leap acceptance criteria. Project milestones and releases have additional end-to-end and qualification gates.

## 5. Scope control

New discoveries are classified as critical, architectural, future opportunity, or out of scope. Work outside the approved Leap is recorded for a later Leap unless it blocks safety or acceptance. Material changes to mission, protected principles, owner authority, or foundational architecture require a written change proposal and explicit owner approval.

## 6. Project progress

Track progress at task, part, Leap, roadmap, requirement, and whole-project levels. Use evidence and acceptance criteria, not lines of code, number of commits, documents, or optimism. Report partial implementation separately from verified completion. Never declare a Leap complete while required parts remain open.
