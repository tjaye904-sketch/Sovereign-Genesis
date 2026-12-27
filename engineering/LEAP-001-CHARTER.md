# LEAP-001 — Architecture Contracts & Threat Model

- **Status:** CLOSED — G2 design accepted, integrated into local `main`, and post-merge verification passed
- **Opened:** 2026-12-26
- **Baseline:** `9314e6c3d13367063af9e262576a44227eda24c51aa078cc86a670486cc6c207`
- **Branch:** `leap/001-architecture-contracts-threat-model`
- **Accountable lead:** Sovereign Genesis engineering coordinator
- **Verification standard:** Project-owned tests and documented self-review are sufficient; independent review is not required by owner decision dated 2026-12-26.
- **Target:** Dell5560, Fedora Linux 45; platform-independent architecture contracts
- **Roadmap alignment:** G2 — Architecture contracts and threat model
- **Resource budget:** CPU-only documentation and static checks; no model inference, GPU, network service, external cloud dependency, sensor access, or production system mutation. Target no more than 10 concurrent build/test jobs; no new runtime dependency.

## Objective

Turn the approved Sovereign founding architecture into a coherent, testable set of platform-independent contracts that define component responsibilities, trust boundaries, authority, data flows, lifecycle, resource budgets, and failure semantics. Produce a threat model that identifies assets, adversaries, abuse cases, mitigations, residual risks, and contract tests. Resolve ambiguity before expanding the G3 cognitive core or building boot/presence capabilities.

## Requirements and constitutional traceability

- `GOV-001`, `MOR-001`, `ACT-001`, `ETH-002`, `EPI-001`, `SUB-001`, `MODEL-001`, `ID-002`, `DEPLOY-001`, `FED-001`, `MEM-001`, `AWR-001`, `BOOT-001`, `UI-001`, `DEV-001`, `REL-001`.
- `constitution/GOVERNANCE.md` §§1–7.
- `constitution/FOUNDATIONAL-CONSTITUTION.md` §§1, 4, 7–11.
- `constitution/MORAL-CONSTITUTION.md` and `constitution/OWNER-RELATIONSHIP.md`.
- `architecture/CANONICAL-ARCHITECTURE.md` §§1–12.
- `architecture/COGNITIVE-ARCHITECTURE-FOUNDATION.md` §§2–12.
- `roadmap/GENESIS-ROADMAP.md`, G2.

## Scope

### Included

1. Component responsibility and dependency contracts for identity, cognition/reasoning, memory, epistemic/provenance, governance/policy, capability/consent, execution, audit, observation/ingestion, curiosity/scheduling, workspace isolation, Presence/interaction, Device Fabric, and substrate adapters.
2. Trust zones, assets, actors, data classifications, trust labels, ingress/egress paths, and data lifecycle.
3. Explicit authority matrix and end-to-end action authorization lifecycle, including owner approval, consent, revocation, revalidation, and fail-closed behavior.
4. Threat model with abuse cases, attack surfaces, STRIDE-style analysis, mitigations, residual risks, and verification requirements.
5. Platform-independent interface conventions, versioning, typed errors, idempotency, deadlines, cancellation, bounded inputs, and compatibility rules.
6. Boot/session lifecycle, recovery and degraded states, desktop/server profiles, and resource budgets.
7. Contract test plan with requirement-to-test traceability and negative/failure cases.
8. Architecture decision records for consequential choices; independent challenge review is optional advisory input, not a G2 exit prerequisite.

### Explicitly excluded

- Production implementation of new identity, policy, authorization, executor, scheduler, memory, Device Fabric, GUI, boot, or sensor components.
- Model selection, downloading, inference integration, GPU enablement, or cloud service dependencies.
- Rewriting the existing G3 cognitive store or importing historical upstream modules.
- Enabling sensors, connecting new devices, enrolling credentials, changing host security settings, or deploying a bootable image.
- Constitutional or foundational mission changes. Such proposals require a separate owner-approved change request.

## Deliverables

| Deliverable | Evidence | Exit condition |
|---|---|---|
| Architecture contract set | `architecture/G2-ARCHITECTURE-CONTRACTS.md`, `architecture/G2-COMPONENT-CATALOG.md` | Every logical component has responsibilities, dependencies, trust/authority boundary, interface, state, resource, failure and test contract |
| Threat model | `security/G2-THREAT-MODEL.md` | Assets, actors, zones, data flows, abuse cases, mitigations, residual risks, and tests are traceable |
| Contract test plan | Included in architecture contract set and `engineering/G2-CONTRACT-TEST-PLAN.md` | Positive, negative, concurrency, recovery, and cross-substrate contract cases are specified |
| Decision records | `decisions/ADR-0002-*.md`, `engineering/G2-OWNER-DECISIONS.md` | Alternatives, rationale, consequences, and owner-only decisions are explicit |
| Governance and traceability update | `HANDOFF.md`, Leap register, project status, requirements registry | Accurate active/closed state and evidence links |

## Work slices and dependencies

| Part | Scope | Dependency | Status |
|---|---|---|---|
| 001.1 | Inventory components, assets, actors, and dependencies | Baseline | COMPLETE — 18 logical components, 9 trust zones, 14 assets, 12 actor classes inventoried |
| 001.2 | Define trust zones, data flows, and provenance/retention contracts | 001.1 | COMPLETE — 8 data flows, data classes, provenance and egress controls drafted |
| 001.3 | Define authority, consent, and action lifecycle contracts | 001.1–001.2 | COMPLETE — authority matrix, distinct evidence types, action lifecycle and approval binding drafted |
| 001.4 | Define platform-neutral interfaces, versioning, errors, and failure semantics | 001.1–001.3 | COMPLETE — typed vocabulary, versioning, error, idempotency and concurrency semantics drafted |
| 001.5 | Define boot/session lifecycle and resource budgets | 001.1–001.4 | COMPLETE — 9 lifecycle states and provisional CPU/RAM/network budgets drafted |
| 001.6 | Threat analysis and mitigations | 001.2–001.5 | COMPLETE — 26 threat scenarios and residual risks drafted |
| 001.7 | Contract test plan, traceability, and owner decisions | 001.1–001.6 | COMPLETE — 46 contract cases mapped; D1–D4 owner-approved; project-wide tests/self-review acceptance standard recorded |
| 001.8 | Final documentation, static consistency checks, closure evidence | 001.7 | COMPLETE — closure record, clean Release build/CTest, and consistency audit recorded 2026-12-26 |

## Dependencies, assumptions, and risks

- G0 governance and the approved founding direction are authoritative.
- Existing G3 persistence code is an implementation input only; it does not establish authority, authentication, consent, encryption, or tamper-proof audit.
- Historical upstream code remains quarantined; its known caller-asserted authority weaknesses are threat inputs, not implementation templates.
- Owner decision (2026-12-26): independent review is not required for any project acceptance gate. G2 acceptance is supported by owner decisions, automated checks, documented self-review, and the explicit test limitations in the closure record.
- The original G2 design snapshot is preserved in the existing history. The complete accepted G2 closure was integrated locally into `main` at `af79dda34976c53237a33027f04be9b53961e24b11e01bd0691c4e8837bc9816`. Remote synchronization is intentionally not required under the owner local-only workflow decision.
- The current local threat model cannot fully qualify firmware, physical access, hardware supply chain, or every future substrate; these remain explicit residual risks.

## Acceptance and exit criteria

- [x] Every logical component has a contract in `architecture/G2-COMPONENT-CATALOG.md`: purpose, owner, inputs/outputs, dependencies, trust boundary, authority, state, failure behavior, resource limits, and linked tests.
- [x] Data flows and trust zones cover local, external, model, sensor, device, peer, storage, and human interaction paths.
- [x] Identity, authentication, intent, consent, authorization, execution, and audit are distinct and cannot be substituted for one another.
- [x] Default-deny, least privilege, scoped/expiring/revocable grants, execution-time revalidation, and fail-closed rules are explicit.
- [x] Threats include malicious/compromised model output, prompt injection, forged authority, replay, confused deputy, privilege escalation, data exfiltration, tampering/rollback, denial of service, malicious peripherals/nodes, and insider/physical compromise.
- [x] Boot/session lifecycle includes quarantine, recovery, degraded/offline, and safe shutdown paths.
- [x] CPU/RAM/storage/network budgets and overload behavior are bounded and testable.
- [x] Contract tests map to requirements and include negative, failure, concurrency, restart, revocation, and cross-substrate cases; the owner accepted the 46-case plan as a specification, not as executed test evidence.
- [x] At least one viable architectural alternative is compared for major choices; whole-system blind spots and deferred details are recorded.
- [x] Owner decisions D1–D4 in `engineering/G2-OWNER-DECISIONS.md` are explicitly resolved: D1=B, D2=B, D3=B, D4=D, owner-approved 2026-12-26.
- [x] Owner confirms project-wide acceptance relies on project-owned tests and documented self-review; independent review is not required.
- [x] Fresh clean Release build and existing CTest suite pass; documentation consistency checks pass (see `engineering/LEAP-001-CLOSURE-RECORD.md`).
- [x] Handoff, Leap register, project status, requirements, and evidence are current; G2 closure feature merged into local `main` and post-merge Release build/CTest passed. Remote synchronization was intentionally not performed under the owner's local-only workflow decision; remote refs are preserved but are not acceptance dependencies.

## Gate and escalation

Any uncertainty about owner authority, constitutional protections, sensor consent, identity root, cryptographic trust anchor, or high-impact data flow is a blocking design question. Do not silently choose a weaker policy. Present a bounded decision with alternatives and consequences for owner direction.

## Phase gate

G2 is accepted as a platform-independent design and contract baseline under the owner decisions and project-wide verification standard dated 2026-12-26. This acceptance does not claim security certification or implementation of the 46 proposed contract cases. Dependent implementation must resolve the relevant deferred protocol details in bounded ADRs and keep affected capabilities disabled until verified. Subsequent Leaps may proceed sequentially after their own dependencies and charters are satisfied.
