# Capability & Requirements Registry

This registry links founding intent, implementation, tests, and release evidence. Every requirement receives a stable ID. Status values: DESIGN, PLANNED, IMPLEMENTING, VERIFIED, BLOCKED, DEFERRED. No requirement is VERIFIED without linked test and evidence records.

| ID | Requirement | Acceptance evidence | Current status |
|---|---|---|---|
| ID-001 | Sovereign identity is intelligence layer, not chatbot | Persistent native system identity: `core/cognitive_substrate/`; self-model and capability inventory remain open | IMPLEMENTING |
| BOOT-001 | Boot directly into Sovereign as the primary OS, with first-run owner enrollment/sign-in and recovery | Cold-boot, owner-authentication, recovery, and dual-boot adoption qualification | PLANNED |
| UI-001 | Polished native GUI and persistent, recognizable, nonintrusive Sovereign Presence | Availability, interaction continuity, accessibility, quiet-hours, decline/defer, and sensor-permission tests | PLANNED |
| INT-001 | Continuous activity after prompts complete | Idle-cycle endurance and scheduler tests | PLANNED |
| CUR-001 | Independent curiosity and inquiry | Reproducible autonomous inquiry traces | PLANNED |
| MEM-001 | Governed persistent memory with provenance | Versioned state/event journal plus typed in-memory memory records and claim graph in `core/memory/`; persistent memory, retrieval, access control, retention enforcement, and physical erasure remain open | IMPLEMENTING |
| WLD-001 | Authorized external observation and ingestion | Source provenance, freshness and isolation tests | PLANNED |
| AWR-001 | Internal and operating-domain awareness | Inventory accuracy and permission tests | PLANNED |
| ENG-001 | Context-sensitive proactive owner engagement | Quiet hours, rate limit, decline/defer tests | PLANNED |
| IDN-001 | Adaptive avatar with versioning and rollback | Preview, rollback, permission and accessibility tests | PLANNED |
| MOR-001 | Protected moral constitution | G2 constitutional invariants and threat analysis: `architecture/G2-ARCHITECTURE-CONTRACTS.md`, `security/G2-THREAT-MODEL.md`; conformance tests planned | DESIGN |
| GOV-001 | Explicit authority classes and owner approval | G2 authority matrix; logical default-deny core and tests in `core/governance/`; production identity, cryptographic receipt, trusted approval UI, durable audit/revocation and executor remain open | IMPLEMENTING |
| DEV-001 | Self-improvement isolated from live system | Sandbox boundary and promotion tests | PLANNED |
| SUB-001 | Platform-independent core contracts | Standard C++ storage API; multi-substrate qualification remains open | IMPLEMENTING |
| FED-001 | Sovereign Device Fabric with discovery, device identity, quarantine, scoped capabilities, secure communication, revocation, and lifecycle management | G2 device-zone and enrollment contract in `architecture/G2-ARCHITECTURE-CONTRACTS.md`; trust tests planned in `engineering/G2-CONTRACT-TEST-PLAN.md` | PLANNED |
| INTG-001 | Coherent cross-capability integration | End-to-end scenario suite | PLANNED |
| REL-001 | Reproducible build and provenance | G3 slice build/test record: `implementation/VERIFICATION-G3-SLICE-1.md`; clean local rebuild and build-provenance verification remain open | IMPLEMENTING |
| GEN-001 | Generalization measured rather than asserted | Held-out, cross-domain evaluation report | PLANNED |
| EPI-001 | Distinguish verified knowledge, inference, assumption, uncertainty, and unknowns | Typed epistemic states, evidence references, opaque test-only validation tokens, confidence metadata, and temporal rules in `core/memory/`; production source validation and calibration pipeline remain open | IMPLEMENTING |
| CAU-001 | Represent causal dependencies and forecast direct/indirect consequences | Causal scenario and prediction-error tests | PLANNED |
| ACT-001 | Separate internal thought, proposal, authorization, and external action | Persistence records in `core/cognitive_substrate/`, logical default-deny policy/receipt core in `core/governance/`, and typed memory domain in `core/memory/`; production identity, durable audit, and executor remain open | IMPLEMENTING |
| ETH-002 | Evaluate effects on direct and indirect stakeholders before consequential action | G2 consequence-aware action boundary: `architecture/G2-ARCHITECTURE-CONTRACTS.md`; scenario tests planned in `engineering/G2-CONTRACT-TEST-PLAN.md` | DESIGN |
| SOC-001 | Represent multiple perspectives, consent, and competing interests | Perspective and consent scenario tests | PLANNED |
| SELF-001 | Detect counter-evidence, correct errors, and retract unsupported conclusions | Contradiction/refutation relations, versioned correction, and terminal retraction transitions in `core/memory/`; persistent owner workflows and retrieval remain open | IMPLEMENTING |
| DEV-002 | Preserve identity, knowledge, and developmental continuity across model replacement | Migration and model-swap contract tests | PLANNED |
| MODEL-001 | Operate the initial cognitive core without GPU or downloaded model | Native C++23 persistence target uses SQLite/OpenSSL; governance and memory domain libraries have no model/GPU/network dependency | IMPLEMENTING |
| ID-002 | Sovereign-owned owner identity, first-run enrollment, authentication, and recovery | G2 identity/session contract in `architecture/G2-ARCHITECTURE-CONTRACTS.md`; implementation and boundary tests planned | DESIGN |
| DEPLOY-001 | First-class desktop and headless server deployment profiles | G2 shared lifecycle and profile contract in `architecture/G2-ARCHITECTURE-CONTRACTS.md`; profile tests planned | DESIGN |

## Requirement lifecycle
Each record must include rationale and originating clause; scope and exclusions; dependencies and threat considerations; implementation location and accountable owner; unit, integration, security, architecture, and acceptance tests as applicable; evidence location, commit, build identity, and documented self-review; known limitations and residual risks.

New requirements enter triage. They do not automatically expand the active phase.
