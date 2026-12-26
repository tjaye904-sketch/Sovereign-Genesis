# LEAP-002 — G3 Authority & Governance Boundary

- **Status:** CLOSED — all in-scope criteria met, locally integrated, and post-merge verified
- **Opened:** 2026-12-26
- **Branch:** `leap/002-g3-authority-governance-boundary`
- **Baseline:** `f15a486147fa533c1684df7c6f0c7e691f167a97747d0e2afb330aef41f49f9b` — clean local `main` after LEAP-001 closeout
- **Host:** Dell5560, Fedora Linux 45
- **Roadmap alignment:** G3 — platform-independent core skeleton
- **Accountable lead:** Sovereign Genesis engineering coordinator
- **Verification standard:** Project-owned tests, static checks, and documented self-review; independent review is not required by owner decision.
- **Resource budget:** CPU-first; no model inference, GPU requirement, cloud service, network service, sensor activation, or live external action. Build/test parallelism capped at 10.

## 1. Objective

Implement the first native, model-independent authority and governance boundary that prevents cognitive records and proposals from being mistaken for permission. Provide typed, testable contracts for authenticated-principal context, action requests, purpose-bound consent, policy decisions, exact owner-approval evidence, scoped grants, authorization receipts, revocation, and execution-time revalidation. Keep this slice inert: it may decide and record whether a request is eligible, but it must not execute external actions or grant itself authority.

## 2. Requirements and traceability

- `GOV-001` — explicit authority classes and owner approval.
- `ACT-001` — thought, proposal, authorization, and action outcome remain distinct.
- `ID-002` — owner identity/session proof boundary; production authenticator is outside this Leap.
- `MOR-001` — protected moral/constitutional policy remains owner-controlled.
- `EPI-001` — decision inputs and provenance remain explicit.
- `REL-001` — reproducible build and focused test evidence.
- G2 contracts: `architecture/G2-ARCHITECTURE-CONTRACTS.md`, especially authority, consent, capability, execution, audit, and failure contracts.
- G2 test plan: applicable cases CT-001 through CT-004, CT-015, CT-019, CT-021, CT-038, and CT-045; CT-046 remains dependent on a trusted presentation surface and is not claimed complete here.

## 3. Scope

### Included

1. Inspect and document the existing `CognitiveStore` API and its explicit non-authority boundary.
2. Define platform-neutral typed contracts for principal/session context, request identity, resource/action/purpose, consent, policy result, approval evidence, capability grant, authorization receipt, and audit decision.
3. Define default-deny policy evaluation, least-privilege scope binding, expiry, revocation, policy-version binding, replay resistance at the logical contract level, and execution-time revalidation.
4. Implement a small CPU-only governance library with deterministic tests and no model, GPU, network, or distro-specific dependency.
5. Provide test-only identity/approval fixtures that cannot be linked into production targets. Production owner authentication and trusted approval presentation remain disabled.
6. Add negative, concurrency, expiry, revocation, tampering, stale-policy, and fail-closed tests mapped to G2 contract cases.
7. Update architecture, implementation map, requirements, project status, handoff, and verification evidence.

### Explicitly excluded

- No passkey/FIDO2 enrollment, TPM/HSM key provisioning, hardware-backed signing, recovery-root ceremony, or production key lifecycle. D1–D4 direction is accepted, but concrete cryptographic protocols remain bounded ADR work.
- No production owner authenticator, trusted GUI approval surface, biometric verification, or sensor access.
- No action executor, shell/process execution, external connector mutation, network access, Device Fabric enrollment, or autonomous action.
- No model integration, model routing, GPU work, or large-model dependency.
- No modification of quarantined `implementation/upstream/`.
- No boot, installer, or host security configuration changes.

## 4. Architecture invariants

- Cognition can create thoughts and inert proposals; it cannot construct authenticated sessions, consent grants, approval evidence, authorization receipts, or executor capabilities.
- A persistence record is evidence only; recording an `AuthorizationRecord` does not grant authority.
- Authentication establishes a principal/session; it does not by itself establish intent, consent, policy permission, or action authorization.
- Owner approval is bound to the exact request digest, resource, action, purpose, scope, and expiry.
- Consent is purpose- and resource-bound and cannot be inferred from presence, biometrics, silence, state, or model output.
- Policy evaluation defaults to deny on unknown, stale, malformed, or unavailable inputs.
- Grants are least-privilege, scoped, expiring, revocable, and revalidated at use time.
- Revocation and one-use receipt consumption have a defined serialization point; races cannot yield duplicate or widened authority.
- No production action is executable in this Leap, even when a test fixture produces an allowed decision.
- The system may describe the owner's state; it may never define the owner's intent.

## 5. Work slices

| Part | Scope | Exit evidence | Status |
|---|---|---|---|
| 002.1 | API and architecture gap inventory | `engineering/LEAP-002-GAP-INVENTORY.md`; public API, tests, CMake graph, G2 contracts inspected | COMPLETE |
| 002.2 | Typed authority contracts and state transitions | `architecture/G3-AUTHORITY-GOVERNANCE-CONTRACTS.md`; invariants, types, state model, errors and tests mapped | COMPLETE |
| 002.3 | Deferred protocol ADRs | `decisions/ADR-0003-g3-authority-core-boundary.md` and `ADR-0004-g3-production-receipt-crypto-deferral.md` | COMPLETE |
| 002.4 | CPU-first policy/authorization implementation | `core/governance/`; separate static library, exact resource/scope policy, logical receipt ledger, no executor | COMPLETE |
| 002.5 | Focused tests and G2 traceability | 15 governance scenarios; Release `-Werror` CTest 4/4; repeated 50x; GCC `-fanalyzer -Werror` CTest 4/4 | COMPLETE |
| 002.6 | Documentation, self-review, and local integration | Clean Release build, CTest, `git diff --check`, evidence record, local main verification | PLANNED |

## 6. Acceptance and exit criteria

- [x] Public API prevents ordinary cognition callers from minting authenticated session, approval, grant, or receipt objects; only the guarded test fixture can construct test evidence.
- [x] Exact canonical request-value equality and scope bind policy decision, consent, approval, and receipt; cryptographic digest/signature is explicitly deferred.
- [x] Unknown, expired, revoked, stale-policy, malformed, replayed, or mismatched evidence fails closed in the logical in-process core.
- [x] Concurrent approval isolation, one-use consumption, and revoke/consume serialization tests pass.
- [x] Cognitive persistence remains an evidence store, not an authority source; `CognitiveStore` is unchanged.
- [x] Test-only fixtures are excluded from the production static library and compiled only into the test executable.
- [x] No executor or external side effect is introduced.
- [x] Applicable logical cases are implemented: CT-004, CT-005, CT-006, CT-007 (session/consent/policy revalidation only), CT-008, CT-021 (typed denial codes), CT-038, and CT-045. CT-001/002/003 are exercised only through test-only session fixtures, not production identity. CT-019 covers request-issuance idempotency only, not executor side effects. CT-009, CT-015, CT-046, and all production identity/crypto/executor cases remain open.
- [x] Fresh Release `-Werror` build, CTest 4/4, repeated CTest 50x, GCC `-fanalyzer -Werror`, and `git diff --check` pass on Dell5560/Fedora 45.
- [x] Documentation, known limitations, self-review, and implementation commit evidence are complete.
- [x] Merge locally to `main` at `481bdff` and pass fresh post-merge Release `-Werror` build 18/18 and CTest 4/4.

## 7. Risks and deferred decisions

- Cryptographic receipt signatures, key custody/rotation, trusted time, monotonic hardware counters, offline recovery, and authenticator ceremony are not selected by D1–D4 alone. Do not invent these details or claim hardware-backed assurance.
- A local software-only test fixture cannot prove production owner identity. Production authority-sensitive capabilities remain disabled until authenticator, trusted confirmation, and key lifecycle protocols are specified and implemented.
- The current local persistence hash chain is not a tamper-proof trust root against an attacker who can rewrite the full database and all local checkpoints.
- No code in this Leap may invoke an external executor.

## 8. Resource and execution controls

No model inference, training, background daemon, GPU, cloud dependency, network service, or sensor activation. Use temporary test databases and bounded CPU/RAM/disk. Preserve all existing history and local backup/archive material. One active Leap only.

## 9. Phase gate

LEAP-002 is CLOSED: all in-scope contracts, implementation, tests, documentation, and local integration criteria passed. Independent review is not required. This Leap does not authorize production owner authentication or consequential execution; those require later, separately scoped work and owner decisions where protocols or permissions remain unresolved.
