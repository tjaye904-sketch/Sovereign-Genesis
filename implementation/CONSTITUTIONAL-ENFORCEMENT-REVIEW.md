# Constitutional enforcement review — recovered baseline

- Review date: 2026-12-25
- Reviewed source: `implementation/upstream/`
- Pinned source commit: `52e9efeb5063db34a37181d4276834d6f53908d1`
- Scope: governance, policy, identity, capability authorization and audit interfaces.
- Status: source-level review only; compilation and tests were not run because the Fedora host currently has no CMake, Ninja, or C++ compiler installed.

## Executive assessment

The recovered implementation contains useful security-oriented mechanisms: an identity service with session validation and owner-authenticated administration, a governance decision ledger, default-deny capability seeds for sensitive execution and sensors, and an append-only hash-chained audit log. These are valuable foundations, but they are not yet a single enforceable constitutional boundary. Several components accept authority claims as caller-supplied parameters and rely on upstream callers to authenticate and authorize them correctly. The new architecture must close that trust gap by making authenticated context and policy enforcement inseparable from protected operations.

No source implementation in `upstream/` was modified during this review.

## Findings

### F-01 — Governance role is supplied by the caller

**Evidence:** `core/governance/governance_service.hpp/.cpp` exposes `RequestDecision`, `Approve`, `Reject`, `Revoke`, and `Override` methods that accept a `GovernanceRole` argument. `Approve`, `Reject`, `Revoke`, and `Override` enforce role rank, but the service itself does not resolve that role from an authenticated session. `SetRule` is a public mutator with no principal/session parameter and returns `void`.

**Risk:** If any caller exposes these methods without a correctly authenticated boundary, a caller can assert `Owner` or modify governance rules. The service API does not make the authentication precondition explicit or mechanically enforce it.

**Required Genesis design:** protected governance operations accept a verified `AuthorityContext` issued by the identity boundary, not a raw role string/enum. Rule mutation must be owner-authorized, audited, versioned, and fail closed on persistence errors. Keep emergency override distinct, visible, reasoned, and revocable where applicable.

**Disposition:** do not expose the recovered service directly as the new public authority API. Wrap or replace behind an authenticated governance facade.

### F-02 — Policy evaluation trusts supplied roles and ignores principal identity

**Evidence:** `core/policy/policy_engine.hpp/.cpp` accepts a `PrincipalId` and a caller-supplied vector of role strings. `Evaluate` and `DryRun` explicitly ignore the principal and calculate authorization from the supplied roles. `SetRule` has no authenticated actor/context parameter.

**Risk:** the policy engine cannot independently establish that the supplied roles belong to the principal. It is safe only if every call site guarantees trusted role resolution and protects rule mutation; that is not enforced by this interface.

**Required Genesis design:** derive roles/authority from a verified session context inside the trusted boundary. Keep policy evaluation pure after trusted context construction. Require authenticated owner authority for policy mutation, version changes, and audit records. Deny unknown roles/actions and stale/revoked sessions.

**Disposition:** retain policy logic as reference; do not treat it as a standalone authorization authority.

### F-03 — Consent is represented as an event field, not a verifiable grant

**Evidence:** `core/capability/capability_types.hpp` defines `EventConsentState::{NotRequired, Granted, Denied}`. `ValidCapabilityEventEnvelope` rejects `Denied` but accepts `NotRequired`. `CapabilityGate::RequireEnvelope` then checks lock/enabled state; it does not resolve a scoped consent grant, validate its owner, purpose, expiry, session, or revocation. The smoke test covers Denied and Granted, but not NotRequired for a sensor capability.

**Risk:** if a sensor capability has already been unlocked/enabled, a forged or incomplete envelope marked `NotRequired` can pass the event-level consent check. Default-locked camera/microphone seeds reduce exposure but do not replace per-session, purpose-bound consent validation.

**Required Genesis design:** camera/microphone and other privacy-sensitive capabilities require a verifiable, scoped, time-bounded consent grant bound to principal/session, sensor, purpose, and capture mode. `NotRequired` must not satisfy a capability whose policy requires consent. Revocation must take effect immediately. Sensor observation must never grant operational authority or define owner intent.

**Disposition:** treat as a high-priority boundary gap. Add negative tests for missing, NotRequired, expired, wrong-purpose, wrong-principal, wrong-session, and revoked grants before sensor paths are enabled.

### F-04 — Capability registry mutators depend on caller discipline

**Evidence:** `core/capability/capability_registry.hpp/.cpp` exposes `Register`, `SetEnabled`, and `SetLockState` without an authenticated authority argument. The source test itself notes that direct registry unlock is a low-level owner-approved transition and that CLI callers additionally require a verified governance decision.

**Risk:** owner approval is a convention at the caller boundary, not an invariant of the registry API. A future integration may accidentally bypass the CLI/governance path.

**Required Genesis design:** split read-only capability inventory from privileged capability administration. Require a one-use, scoped, authenticated authorization receipt for unlock/enable/register of protected capabilities. Keep defaults deny/locked and make unknown capabilities deny.

**Disposition:** do not expose registry mutators to cognitive or plugin-facing interfaces.

### F-05 — Identity and host authentication must remain distinct

**Evidence:** `core/identity/identity_service.hpp` contains session-based owner administration and comments that local recovery requires OS authorization at the CLI. Owner face and trusted-device providers verify method-specific proofs; Core issues the session.

**Risk:** the identity subsystem is a useful source for principal/session lifecycle, but host OS authorization and biometric/device proofs are separate trust roots. A biometric match or device presence must not by itself imply user intent or broad operational authority.

**Required Genesis design:** distinguish (a) owner identity proof, (b) active authenticated session, (c) explicit action consent, and (d) capability authorization. Use step-up verification for sensitive operations where appropriate. Keep sensors opt-in and biometric-derived state warn-only.

**Disposition:** preserve the separation already described in the source comments; strengthen it in the new typed interfaces.

### F-06 — Persistence and audit guarantees require independent qualification

**Evidence:** governance decision writes use temporary-file rename, while policy and capability registry writes use direct truncating file writes. Audit has a hash-chain verification API, but hash chaining alone does not establish tamper resistance if the storage root and key material are controlled by the same compromised process/account.

**Risk:** crash consistency, file permissions, symlink handling, rollback detection, fsync durability, and trust-anchor protection need explicit qualification. A valid hash chain can be rewritten by an actor who can rewrite the entire file.

**Required Genesis design:** use a transactional persistence abstraction with atomic replacement, restrictive permissions, crash recovery and explicit durability semantics. Protect audit checkpoints/keys outside the writable audit stream or use a stronger platform-backed trust anchor when available. Test tampering, truncation, rollback and crash boundaries.

**Disposition:** do not claim durable or tamper-proof governance/audit solely from the historical smoke tests.

## Constitutional enforcement contract for the new core

1. **Identity is not authority:** identity proof establishes who is present; authority is a separate, scoped, expiring grant.
2. **Intent is explicit:** a request, plan, biometric observation, presence signal, or inferred preference is not consent to act.
3. **Default deny:** unknown principals, roles, actions, capabilities, sessions, grants, providers and policy versions are denied.
4. **Authority is unforgeable at the API boundary:** protected methods receive a non-publicly-constructible verified context or authorization receipt, not caller-asserted role labels.
5. **Least privilege:** grants bind actor, action, resource, scope, purpose, environment, time window and policy version.
6. **Owner approval:** destructive, external, financial, security-sensitive, persistent self-modification, and protected-governance changes require explicit owner approval.
7. **Separation of duties:** cognition may propose; governance evaluates; identity authenticates; capability control authorizes; executor performs; audit records.
8. **Revocation and revalidation:** sessions, grants, providers, and policy versions are revalidated at execution time, not only at planning time.
9. **Audit without leakage:** record decision provenance and outcome while excluding credentials, raw prompts, sensor frames, embeddings and secrets by default.
10. **Constitution protection:** no ordinary runtime API can rewrite foundational/moral constitutions or elevate its own authority.

## Next implementation sequence

1. Define the platform-independent authority types and trust boundaries in the Genesis core (principal/session reference, authority class, scoped grant, decision, authorization receipt, policy version, audit event).
2. Add a governance facade that accepts verified identity context and is the only route for policy/rule mutation and protected decisions.
3. Add capability authorization that binds consent and capability grants to action/resource/purpose/session and revalidates at execution.
4. Connect the audit boundary and transactional persistence with tamper/rollback/crash tests.
5. Only then adapt recovered identity/governance/policy/capability modules behind the new contracts.

## Verification limitation at review time

At the time of this source review, the Dell Fedora host lacked CMake, Ninja, and a C++ compiler; the historical source was therefore not compiled or tested as part of this review. This was an environment snapshot, not a permanent host limitation.

## Subsequent Genesis verification update — 2026-12-25

The host toolchain and SQLite/OpenSSL development dependencies are now installed and detected. The new Genesis-native `core/cognitive_substrate/` target configures, builds, and passes its focused tests. This does **not** retroactively compile or qualify the recovered `implementation/upstream/` code. The historical tree remains unchanged and quarantined pending its own bounded dependency/security review and test run.
