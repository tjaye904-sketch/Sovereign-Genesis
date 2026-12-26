# G3 Authority & Governance Contracts — LEAP-002

- **Status:** IMPLEMENTED AND TESTED — logical in-process slice; production authority remains disabled
- **Version:** 0.1.0
- **Parent:** `engineering/LEAP-002-CHARTER.md`
- **Normative basis:** G2 authority model in `architecture/G2-ARCHITECTURE-CONTRACTS.md` §§5, 7, 8 and component catalog §§2.3–2.12

## 1. Purpose and boundary

This contract defines the first native governance boundary between cognition and operational authority. The first CPU-first, model-independent in-process implementation now exists in `core/governance/`. It normalizes requests, evaluates policy, verifies logical consent/approval evidence, issues short-lived process-local receipts, and validates/revokes them. It cannot perform actions. Implementation evidence and limitations are recorded in `implementation/G3-AUTHORITY-GOVERNANCE-RECORD.md`.

This first slice is not a production authenticator or cryptographic trust service. Test-only issuers may construct otherwise opaque evidence for deterministic tests. Production authority issuance remains unavailable until owner authentication, trusted approval presentation, key custody/signing, trusted time, and durable revocation protocols are implemented and tested.

## 2. Non-negotiable invariants

1. Cognition may create thoughts, hypotheses, plans, and inert proposals; it cannot mint authenticated sessions, consent, owner approvals, grants, or receipts.
2. `CognitiveStore` remains an evidence/persistence primitive. `EventClass::AuthorizationRecord` never grants authority.
3. Installation identity, human principal identity, authenticated session, request intent, consent, policy decision, owner approval, authorization receipt, and execution outcome are distinct types.
4. Authentication alone is never sufficient to authorize an action. Presence, biometrics, physiology, proximity, silence, inferred preference, and model output are not consent or intent.
5. Policy evaluation is default-deny. Unknown action, resource, purpose, scope, policy version, principal, or evidence denies.
6. Approval and consent bind to the exact canonical request and cannot be reused for a different target, purpose, payload, scope, or session.
7. Grants are least-privilege, purpose-bound, resource-bound, expiring, revocable, and revalidated at use time.
8. Revocation and one-use receipt consumption share a defined serialization point. A race cannot issue or consume duplicate authority.
9. Fail closed on stale, malformed, expired, revoked, replayed, mismatched, unavailable, or uncertain evidence.
10. No executor, shell/process launcher, connector mutation, sensor, network service, or consequential side effect is introduced in LEAP-002.

## 3. Typed vocabulary

`AuthenticationStrength` is limited to the owner-session proof level (for example, passkey and risk-based step-up). It is not a statement about D3 hardware signing-key custody; authentication proof and cryptographic signing keys remain distinct trust domains. Biometrics, when later enabled, are only local convenience signals and do not independently create consent or action authority.

The following are semantic types. Exact serialization and production cryptographic representations are deferred. Public APIs use strongly typed identifiers rather than arbitrary role strings or generic JSON maps.

| Type | Required fields / meaning | Issuance rule |
|---|---|---|
| `PrincipalId` | Stable opaque human or service principal identifier | Identity boundary only; not installation UUID |
| `SessionId` | Opaque session identifier | Session issuer only |
| `AuthenticatedSession` | Principal, session ID, authentication strength, channel, issued-at, expiry, revocation generation | Non-public constructor; test-only fixture in this Leap |
| `ActionId` | Registered operation identifier | Registry-controlled; unknown IDs deny |
| `ResourceRef` | Resource type and stable resource identity | Validated against request policy |
| `PurposeId` | Enumerated purpose | Must be registered and policy-allowed |
| `Scope` | Exact operation, fields, quantity, destination/target constraints | Bounded and canonicalized; no wildcard escalation |
| `PolicyVersion` | Immutable policy version reference | Policy store only |
| `PolicyRule` | Registered action/resource/purpose, exact resource and scope allow-lists, minimum session strength, consent requirement, owner-approval requirement, required owner principal, bounded receipt lifetime | Protected policy store; in-process snapshot only in this slice |
| `AuthorizationRequest` | Request ID, principal/session, action, resource, purpose, scope, environment, canonical request binding, deadline | Built by request normalizer from explicit request context |
| `ConsentGrant` | Grant ID, principal/session, resource, purpose, data scope, issued-at, expiry, revocation generation | Consent authority only; test-only issuer initially |
| `PolicyDecision` | Allow/deny, reason code, policy version, approval/consent requirements | Policy engine only |
| `OwnerApproval` | Explicit owner approver/session (distinct from requesting actor), canonical request binding, exact scope, issued-at, expiry, one-use nonce | Trusted approval boundary validates the owner session; test-only fixture initially |
| `CapabilityGrant` | Grant ID, request binding, principal/session, action/resource/purpose/scope, policy version, expiry, revocation generation, one-use semantics | Capability authority only |
| `AuthorizationReceipt` | Opaque handle to exact grant and one-use consumption state | Capability authority only; never exposed to cognition |
| `ExecutionOutcome` | Completed/failed/partial/unknown result classification | Future executor only; no executor in this Leap |
| `AuditDecisionRecord` | Correlation ID, request binding, decision, reason, policy version, minimal provenance | Audit port; persistence integration is separate |

## 4. Request binding

A request is normalized to a canonical, deterministic representation containing principal, session, action, resource, purpose, exact scope, environment, and payload/target reference. Approval, consent, decision, grant, and receipt must all refer to the same canonical representation.

For LEAP-002 tests, exact canonical-value equality may be used to prove binding. This is not a cryptographic digest and MUST NOT be described as unforgeable. Production request digest algorithms, signing format, key purpose separation, key rotation, and verifier behavior are deferred to ADRs and later implementation.

## 5. State model

```text
REQUESTED
  -> NORMALIZED
  -> SESSION_VALIDATED
  -> CONSENT_VALIDATED (when required)
  -> POLICY_ALLOWED
  -> OWNER_APPROVED (when required)
  -> GRANTED
  -> CONSUMED

Any stage may transition to DENIED when evidence is missing, invalid, stale, mismatched, or policy rejects.
GRANTED may transition to REVOKED or EXPIRED before consumption.
CONSUMED, DENIED, REVOKED, and EXPIRED are terminal for that receipt.
```

No implicit transition exists. A new target, scope, purpose, payload, policy version, session, or request requires a new evaluation and approval.

## 6. Policy evaluation contract

Inputs: normalized `AuthorizationRequest`, current `AuthenticatedSession`, policy snapshot/version, consent evidence if required, owner approval if required, and current time/revocation state.

Output: typed `PolicyDecision`. The evaluator MUST:

- reject unknown or unregistered action/resource/purpose combinations;
- reject expired, revoked, wrong-principal, wrong-session, wrong-channel, or insufficient-strength sessions;
- require purpose/resource/scope-matched consent where applicable;
- require exact request-bound owner approval for consequential operations;
- enforce least privilege and bounded scope;
- reject stale policy versions and unknown environmental states;
- produce deterministic reason codes;
- default deny on any missing dependency or exception.

The policy rule names the required owner principal separately from the requesting actor. The approval provider must authenticate that owner session; the logical core only checks the test-issued approval object and exact request binding. The policy engine never authenticates, captures consent, presents approval, issues receipts, or executes actions.

## 7. Capability issuance and validation

Issuance occurs only after session validation, required consent, policy allow, and required owner approval. A grant binds the exact canonical request, principal/session, action, resource, purpose, scope, environment, policy version, expiry, nonce, and one-use semantics.

Validation occurs at the use boundary and rechecks current session state, policy version, grant expiry, revocation, request binding, target identity, and consumption status. A grant cannot be widened or reused.

Revocation and consumption MUST be serialized under one ledger lock/transaction. Exactly one concurrent consumer may transition a valid one-use grant from `GRANTED` to `CONSUMED`. A revocation that wins the serialization point blocks consumption. A consumption that wins first is recorded as consumed; later revocation cannot undo an already-consumed authorization. Since LEAP-002 has no executor, this only tests the authorization state transition and does not claim control over external side effects.

## 8. Error and failure semantics

The core returns typed outcomes for `DENIED`, `EXPIRED`, `REVOKED`, `REPLAYED`, `MISMATCHED`, `STALE_POLICY`, `INVALID_EVIDENCE`, `UNAVAILABLE`, and `INTERNAL_ERROR`. No exception, missing policy, missing consent, unavailable clock, or malformed input may be converted into allow. Public errors disclose only bounded reason codes, not secrets.

## 9. Persistence and audit boundary

The implemented authorization ledger is process-local for deterministic semantics and tests. It is not durable across process restart and cannot authorize production actions. The existing `CognitiveStore` may record minimal decision evidence, but that record is not a source of authority and must not be treated as a receipt store. Durable grant/revocation state, authenticated audit records, external checkpoints, and crash recovery require later design and tests.

## 10. Required tests and G2 traceability

| Test group | G2 cases | Required assertions |
|---|---|---|
| Session authenticity boundary | CT-001, CT-002, CT-003 | Test fixture only can issue sessions; wrong/expired/revoked session denied; caller role strings ignored |
| Default-deny policy | CT-004, CT-021 | Unknown action/resource/purpose/policy denies with typed reason |
| Exact request binding | CT-005 | Changed target/scope/purpose/session invalidates consent/approval/grant |
| Consent binding | CT-008, CT-009 | Missing, expired, wrong-purpose or inferred consent denied |
| Receipt expiry/replay | CT-006, CT-007 | Expiry, replay, stale policy and revocation fail closed |
| Audit dependency seam | CT-015 | If a future protected action requires audit and audit is unavailable, it remains denied; no executor in this Leap |
| Inert proposals | CT-010 | Proposal and AuthorizationRecord do not create grants or execute anything |
| Concurrency and serialization | CT-038, CT-045 | Concurrent approvals stay isolated; revoke/consume race has one deterministic winner |
| Trusted approval presentation | CT-046 | Explicitly deferred; no UI trust claim in LEAP-002 |

## 11. Explicit non-goals

No production FIDO2/passkey integration, hardware key provisioning, cryptographic signature protocol, TPM monotonic counter, offline recovery root, trusted GUI, biometric, sensor, executor, network, connector mutation, Device Fabric, or model integration. These remain disabled until their own protocol and test gates are satisfied.
