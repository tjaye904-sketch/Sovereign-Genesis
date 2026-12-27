# Owner Governance Decision — Local Workflow and Verification Standard

- **Date:** 2026-12-26
- **Authority:** Explicit project-owner direction
- **Applies to:** All Sovereign Genesis Leaps, phases, components, and project acceptance gates

## Decisions

1. The owner is the sole project developer. Independent review or independent verification is not required for any project acceptance gate.
2. Project-owned automated tests, builds, static checks, security checks, traceability checks, and documented self-review are sufficient verification evidence for project acceptance.
3. GitHub is not a project dependency. Development, branching, integration, commits, tags, backups, and verification remain local to the Dell unless the owner later changes this direction.
4. Existing remotes and remote-tracking refs are preserved as historical metadata; routine work must not fetch, push, create pull requests, or require remote synchronization. Do not delete remotes or historical refs without explicit owner approval.
5. Verification reports must state exact test scope, commands, environment, results, and limitations. A test that was not run is not passed. Self-review and automated checks must not be described as independent review.
6. Owner approval remains required for changes to protected principles, authority boundaries, sensitive permissions, consequential actions, and any decision reserved to the owner.

## Consequences

- Remove independent-review requirements from project charters, phase gates, and build/release procedures.
- Retain substantive testing, security analysis, negative/failure-mode testing, regression coverage, and evidence preservation.
- Use local `main` as the integration baseline. Preserve feature branches and tags until closure evidence and backups are established.
- No GitHub sign-in, PR, push, or remote approval may block a Leap.

This decision changes the project's process requirements. It does not claim that any capability is secure, tested, qualified, or operational without corresponding evidence.
