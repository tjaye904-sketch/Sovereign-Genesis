# G2 Component Contract Catalog

- **Status:** OWNER-ACCEPTED G2 design baseline (2026-12-26); implementation remains future work
- **Parent contract:** `architecture/G2-ARCHITECTURE-CONTRACTS.md`
- **Scope:** Logical ownership, interfaces, dependencies, authority, state, failure, resource bounds, and acceptance tests for each initial component
- **Important:** These are logical component-owner roles, not assigned human maintainers. Contracts are design requirements; they are not evidence of implementation.

## 1. Contract rules

Every component MUST:

- have one logical owner role and one authoritative state owner for each mutable datum;
- expose typed, versioned inputs and outputs; never accept caller-asserted authority fields;
- declare dependencies and trust boundaries;
- enforce its own input, time, concurrency, and resource bounds;
- return typed errors and never convert an integrity/authorization failure into success;
- emit privacy-minimizing correlation/audit metadata for protected operations;
- provide positive and negative contract tests, including the absence of forbidden side effects.

## 2. Component contracts

### 2.1 Substrate adapter

- **Logical owner:** Platform integration.
- **Purpose/state:** Reports supported OS/hardware capabilities and performs explicitly requested platform operations; owns adapter capability/version inventory, not system policy.
- **Inputs:** Typed capability query or registered operation request with deadline and caller context.
- **Outputs:** Versioned capability description, bounded result, or typed unsupported/unavailable error.
- **Dependencies:** OS/kernel APIs, drivers, storage, boot, display/audio and service-management adapters.
- **Trust/authority:** Privileged platform boundary; cannot define owner identity, policy, or grants. Adapter selection cannot widen authority.
- **Failure:** Report unavailable/unsupported; no silent fallback to weaker security or alternate target.
- **Resource bounds:** Per-call deadline, bounded result size, allowlisted operation set; no generic shell interface.
- **Tests:** CT-021, CT-034, CT-036.

### 2.2 Boot/session supervisor

- **Logical owner:** Runtime lifecycle.
- **Purpose/state:** Owns startup/readiness/recovery/shutdown state machine and service dependency graph.
- **Inputs:** Platform integrity results, service health, policy readiness, shutdown/update requests.
- **Outputs:** Explicit lifecycle state, readiness report, degraded-mode reason, shutdown completion/uncertainty.
- **Dependencies:** Substrate adapter, identity, governance, audit, memory, quarantine, Presence.
- **Trust/authority:** May gate availability of components; cannot mint owner sessions or authorize actions.
- **Failure:** Consequential execution remains disabled until required controls are ready; recovery path stays available without privilege bypass.
- **Resource bounds:** Bounded startup deadlines and retry counts; serialized state transitions; no infinite restart loop.
- **Tests:** CT-028, CT-029, CT-036.

### 2.3 Identity provider

- **Logical owner:** Identity and authentication.
- **Purpose/state:** Verifies owner/other-user identity proofs, enrollment, authenticator status, and session lifecycle; owns identity and authenticator metadata.
- **Inputs:** Authenticator-specific proof, enrollment challenge, session refresh/revoke request.
- **Outputs:** Principal proof result, authentication strength, session lifecycle event; not an authorization decision.
- **Dependencies:** Protected key/credential provider, trusted time, approved authenticators, audit.
- **Trust/authority:** Authentication boundary; no raw role or blanket authority. System installation identity is not a human principal.
- **Failure:** Reject invalid, stale, revoked, ambiguous, or weak proof; rate-limit repeated failures.
- **Resource bounds:** Bounded proof size, challenge lifetime, attempt rate, session count, and verification deadline.
- **Tests:** CT-001, CT-003, CT-007.

### 2.4 Session context issuer

- **Logical owner:** Security context boundary.
- **Purpose/state:** Converts verified identity results into opaque, time-bounded authenticated session contexts; owns session binding/revocation state or a reference to its authoritative owner.
- **Inputs:** Verified identity result and current authenticator/session status.
- **Outputs:** Non-publicly-constructible `AuthenticatedSession` or typed denial.
- **Dependencies:** Identity provider, trusted time, protected integrity/key service, audit.
- **Trust/authority:** Sole issuer of authenticated session contexts. Serialized fields are untrusted until revalidated.
- **Failure:** Fail closed on issuer/key/time/revocation uncertainty; never accept a caller-provided principal or role as proof.
- **Resource bounds:** Bounded session lifetime, refresh rate, token size, and validation time.
- **Tests:** CT-002, CT-003, CT-007.

### 2.5 Cognition and reasoning

- **Logical owner:** Cognitive core.
- **Purpose/state:** Produces hypotheses, reasoning traces, plans, uncertainty, and inert proposals; owns transient reasoning/task state only.
- **Inputs:** Explicit requests, purpose-filtered memory, provenance-bearing observations, policy summaries, model results as untrusted data.
- **Outputs:** Typed conclusions, uncertainty, proposals, and bounded task requests.
- **Dependencies:** Memory access port, epistemic service, scheduler, model adapter (optional), governance query port.
- **Trust/authority:** Class A cognition; cannot issue consent, approve, mint receipts, invoke privileged executors, or run generated code without an owner-granted sandbox scope.
- **Failure:** Mark unknown/uncertain; cancel/defer at deadline or budget; do not invent authority or silently broaden context.
- **Resource bounds:** Configured token/context and memory budgets; at most two background tasks by default; cancellable and low-priority.
- **Tests:** CT-010, CT-011, CT-030, CT-031, CT-032, CT-041.

### 2.6 Epistemic and provenance service

- **Logical owner:** Evidence integrity.
- **Purpose/state:** Maintains source, trust, confidence, uncertainty, corroboration, dispute, and transformation lineage metadata.
- **Inputs:** Connector/model/user/device observations and validation evidence.
- **Outputs:** Provenance envelope and epistemic status; no policy or action authority.
- **Dependencies:** Ingestion, trusted time, source identity registry, memory.
- **Trust/authority:** Treats all external/model content as untrusted until independently corroborated; labels are not cryptographic proof.
- **Failure:** Preserve unknown/assumed status; reject malformed or incomplete required provenance.
- **Resource bounds:** Maximum payload size/depth, lineage fan-out, source lookup time, and retained metadata per item.
- **Tests:** CT-012, CT-016.

### 2.7 Memory service

- **Logical owner:** Memory architecture.
- **Purpose/state:** Owns working, episodic, semantic, procedural, and project-memory semantics, retention, correction, export, deletion, and access metadata.
- **Inputs:** Provenance-bearing records, authenticated caller context, purpose, retrieval/write request.
- **Outputs:** Purpose-filtered records, revision conflicts, retention decisions, or typed denial.
- **Dependencies:** Low-level cognitive store, governance access policy, consent/privacy, audit, protected storage provider.
- **Trust/authority:** Raw `CognitiveStore` APIs remain internal; model/plugin/UI/network callers cannot read or write the database directly.
- **Failure:** Deny writes on integrity/schema uncertainty; disclose read limitations; never silently restore deleted data.
- **Resource bounds:** Per-query result/byte limits, bounded retrieval time, storage quotas, retention and compaction budgets.
- **Tests:** CT-013, CT-014, CT-017, CT-018, CT-033.

### 2.8 Governance and policy engine

- **Logical owner:** Policy and constitutional enforcement.
- **Purpose/state:** Evaluates typed requests against immutable/versioned policy and returns allow/deny, rationale code, and approval requirements; owns policy versions and decision state.
- **Inputs:** Verified session context, registered action/resource, purpose/scope, consent evidence, environment and policy version.
- **Outputs:** Typed `PolicyDecision`; never executes operations.
- **Dependencies:** Session context issuer, consent service, protected policy store, consequence assessment, audit.
- **Trust/authority:** Default deny. Reject raw role strings, unknown actions, stale versions, and untrusted model instructions. Protected mutation requires owner-approved change workflow.
- **Failure:** Deny when policy is missing, corrupt, unavailable, ambiguous, or unsupported.
- **Resource bounds:** Bounded policy size/rule count, deterministic evaluation deadline, bounded explanation output.
- **Tests:** CT-002, CT-004, CT-007, CT-038, CT-040.

### 2.9 Consent and privacy service

- **Logical owner:** Consent and data protection.
- **Purpose/state:** Manages purpose-bound grants for sensors and personal/sensitive data, including expiry and revocation.
- **Inputs:** Authenticated owner consent action, resource/sensor identity, purpose, data scope, capture mode, expiry.
- **Outputs:** Verifiable `ConsentGrant`, denial, expiry, or revocation result.
- **Dependencies:** Identity/session, Presence, trusted time, capability authority, audit.
- **Trust/authority:** Silence, presence, biometric match, physiological signal, inferred preference, or default configuration never creates consent.
- **Failure:** Deny acquisition/access if grant is absent, expired, mismatched, or revoked; revocation stops new collection.
- **Resource bounds:** Bounded grant count, duration, scope, renewal rate, and revocation propagation deadline.
- **Tests:** CT-008, CT-009, CT-039, CT-043.

### 2.10 Capability authority

- **Logical owner:** Capability and authorization issuance.
- **Purpose/state:** Issues and revokes narrowly scoped capabilities and opaque authorization receipts; owns grant/receipt metadata and policy binding.
- **Inputs:** Verified session, policy decision, consent evidence, exact request digest, owner approval where required.
- **Outputs:** Opaque receipt delivered directly to executor, or typed denial; cognition never receives receipt material.
- **Dependencies:** Identity/session, governance, consent, protected key service, trusted time, revocation state, audit.
- **Trust/authority:** Sole receipt issuer; receipt binds principal/session, action, resource, scope, purpose, environment, policy version, nonce, expiry, and idempotency reference.
- **Failure:** Deny on signing/validation/revocation/time uncertainty; never downgrade to unsigned approval.
- **Resource bounds:** One receipt per exact operation or bounded declared batch; short expiry, bounded issuance rate and revocation lookup.
- **Tests:** CT-003, CT-005, CT-006, CT-007, CT-019, CT-037, CT-045.

### 2.11 Action executor

- **Logical owner:** Controlled operations.
- **Purpose/state:** Performs registered platform or connector operations after final receipt validation; owns operation correlation and execution state.
- **Inputs:** Typed operation request and receipt delivered over the trusted broker path; current target identity.
- **Outputs:** Completed, failed, partial, or unknown outcome with bounded result reference.
- **Dependencies:** Capability authority, substrate/connector adapter, audit, idempotency store.
- **Trust/authority:** Cannot make policy decisions, mint receipts, or widen scope. It revalidates immediately before side effect.
- **Failure:** Never blindly retry an unknown outcome; reconcile before retry; audit partial side effects.
- **Resource bounds:** Per-action deadline, payload/quantity limits, concurrency quotas, retry budget, and cancellation semantics.
- **Tests:** CT-005, CT-006, CT-007, CT-019, CT-020, CT-022, CT-037, CT-038, CT-042, CT-045.

### 2.12 Audit service

- **Logical owner:** Security audit and evidence integrity.
- **Purpose/state:** Records minimal authorization, consent, policy, execution, revocation, update, and failure events; owns append sequence and checkpoint metadata.
- **Inputs:** Structured pre-action intent and post-action outcome events with correlation/idempotency IDs and approved fields from trust boundaries.
- **Outputs:** Durable append receipt, integrity checkpoint, or typed failure.
- **Dependencies:** Protected storage, trusted time, key/checkpoint provider, access-control policy.
- **Trust/authority:** No secrets/raw prompts/raw sensor frames by default; audit never grants permission.
- **Failure:** If pre-action audit fails, the side effect does not start. If post-action audit fails after a side effect, mark the operation unresolved, block blind retry, and reconcile before another attempt.
- **Resource bounds:** Bounded event size, write latency, queue depth, reserved disk space, retention and rotation policy.
- **Tests:** CT-014, CT-015, CT-020, CT-033, CT-044.

### 2.13 Observation and ingestion service

- **Logical owner:** World observation and data ingestion.
- **Purpose/state:** Retrieves authorized content, parses in isolated workers, normalizes it, and attaches provenance; owns ingestion job state.
- **Inputs:** Read-only connector requests, consent/capability scope, source metadata, payloads.
- **Outputs:** Quarantined normalized observations or typed source/parser error.
- **Dependencies:** Connector workers, parser sandbox, provenance service, consent, memory.
- **Trust/authority:** No external writes by default; cannot execute content or change policy; source content remains untrusted data.
- **Failure:** Quarantine malformed/oversized/hostile payload; no fallback to unsafe parser or broader egress.
- **Resource bounds:** Byte/depth/time limits, per-source rate limit, concurrent parser limit, bounded redirects and response count.
- **Tests:** CT-012, CT-016, CT-042.

### 2.14 Curiosity and scheduler

- **Logical owner:** Inquiry lifecycle and resource scheduling.
- **Purpose/state:** Creates and prioritizes bounded inquiries, records progress, and pauses/resumes under owner and resource policy.
- **Inputs:** Approved topics, known gaps, source allowlist, quiet-hours policy, resource state.
- **Outputs:** Inquiry plans and bounded read-only research requests; proposals for experiments.
- **Dependencies:** Cognition, observation, memory, owner engagement policy, workspace supervisor, resource governor.
- **Trust/authority:** No code execution, external writes, sensor activation, or policy mutation without explicit owner grant.
- **Failure:** Pause/defer on budget, network, consent, quiet-hours, or policy exhaustion; no infinite retry.
- **Resource bounds:** At most two background tasks by default, low CPU priority, per-inquiry deadline and network budget, bounded queue.
- **Tests:** CT-031, CT-032, CT-041, CT-042, CT-043.

### 2.15 Workspace supervisor

- **Logical owner:** Isolation and experimentation.
- **Purpose/state:** Creates disposable, restricted workspaces; records artifact provenance and promotion proposals.
- **Inputs:** Owner-granted experiment scope, task specification, pinned dependencies, resource quota.
- **Outputs:** Isolated result/artifact, test evidence, or typed failure; no direct production promotion.
- **Dependencies:** Substrate sandbox adapter, build tooling, artifact store, audit, approval workflow.
- **Trust/authority:** Generated code is a proposal until explicit owner authorization to execute in a bounded sandbox; no production secrets or protected mounts by default.
- **Failure:** Destroy/retain workspace according to declared policy; preserve evidence; never promote on failure/uncertainty.
- **Resource bounds:** Per-workspace CPU/RAM/disk/network/process/time quotas and concurrent-workspace cap.
- **Tests:** CT-026, CT-027, CT-041.

### 2.16 Presence and interaction

- **Logical owner:** Owner-facing experience.
- **Purpose/state:** Provides accessible GUI/text/voice interaction, availability, explicit approval preview, and owner feedback/decline/defer state.
- **Inputs:** Authenticated channel context, proposals, lifecycle state, sensor permission state, owner preferences.
- **Outputs:** Explicit owner requests, approval/decline/deferral evidence, visible availability and sensor state.
- **Dependencies:** Identity/session, governance, consent, boot supervisor, display/audio adapters.
- **Trust/authority:** Frontend is a separate first-party trusted presentation process in the trusted computing base, with signed startup and no policy/key-store access; third-party extensions cannot intercept approval. It cannot infer intent from presence or sensors and does not enable sensors merely by displaying Presence. Approval input is sent through an authenticated broker and binds to the exact request digest. High-impact approval requires an integrity-protected confirmation surface or independent trusted authenticator; otherwise deny/defer.
- **Failure:** Fall back to accessible recovery/text channel; do not fabricate approval or sensor state.
- **Resource bounds:** Bounded notifications/frequency, quiet-hours policy, audio/camera off until separately authorized.
- **Tests:** CT-005, CT-009, CT-039, CT-043, CT-046.

### 2.17 Device Fabric

- **Logical owner:** Device identity, enrollment, and federation.
- **Purpose/state:** Discovers, quarantines, enrolls, scopes, revokes, and tracks lifecycle of devices/nodes.
- **Inputs:** Device proofs, capability descriptors, owner admission decisions, peer requests.
- **Outputs:** Per-node trust state, scoped grants, revocation and health events.
- **Dependencies:** Identity, capability authority, quarantine broker, secure transport adapter, audit.
- **Trust/authority:** New nodes remain quarantined; no shared universal credentials; discovery is not trust and connectivity is not authorization.
- **Failure:** Deny access on proof/revocation/transport uncertainty; offline peers are restricted by explicit expiry policy.
- **Resource bounds:** Per-node quotas, bounded discovery/proof time, rate-limited enrollment, bounded peer fan-out and message size.
- **Tests:** CT-023, CT-024, CT-025, CT-035, CT-039.

### 2.18 Model adapter

- **Logical owner:** Replaceable inference integration.
- **Purpose/state:** Calls an optional local or remote inference engine and reports model/runtime provenance; owns request correlation, not memory or identity.
- **Inputs:** Explicitly released, purpose-filtered context and bounded inference request.
- **Outputs:** Untrusted generated result with model/runtime identity and timing metadata.
- **Dependencies:** Isolated model worker, context selector, resource governor, optional model runtime.
- **Trust/authority:** Model output is untrusted data; no policy, credential, memory, owner identity, or action authority. No ambient network access.
- **Failure:** Timeout/unavailable is explicit; no automatic provider switch that widens data release or changes retention.
- **Resource bounds:** Per-request token/context/time/CPU/RAM budget; separate optional model budget; cancellation and concurrency cap.
- **Tests:** CT-011, CT-013, CT-030.

## 3. Contract acceptance

A component contract is accepted only when its owner role, inputs/outputs, dependencies, authority boundary, state ownership, failure semantics, resource bounds, and linked test cases are reviewed together. Any component that cannot meet its isolation or authority contract remains disabled or limited to a safe read-only mode. Planned test identifiers do not imply implementation or execution.
