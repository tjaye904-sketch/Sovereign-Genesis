# G2 Architecture Contracts — Sovereign Genesis

- **Status:** OWNER-ACCEPTED G2 design baseline (2026-12-26); implementation remains future work
- **Version:** 0.1.0
- **Scope:** Platform-independent logical architecture, component boundaries, trust/data flows, authority, lifecycle, resource limits, and interface semantics
- **Normative language:** MUST / MUST NOT are mandatory contract requirements; SHOULD / SHOULD NOT are strong defaults with documented exceptions; MAY is optional.
- **Implementation status:** Design only. The existing cognitive store is a persistence slice, not evidence that the contracts below are implemented.

## 1. Architectural intent and constraints

Sovereign Intelligence is the native intelligence, operations, and interaction layer of a bootable environment. Linux, desktop environments, hypervisors, and future substrates provide replaceable infrastructure. The core must remain useful locally and without a model, GPU, cloud service, or network connection for essential local functions.

The architecture separates five concerns that must never collapse into one authority:

1. **Cognition** forms hypotheses, reasons, plans, and proposals.
2. **Identity** establishes a principal and authenticated session from verifiable proof.
3. **Governance** evaluates policy and determines whether a requested operation is permitted.
4. **Execution** performs only an operation carrying a valid, scoped, current authorization receipt.
5. **Audit** records the request, decision, approval evidence, execution result, and relevant integrity metadata.

The system may describe the owner's state; it MUST NOT infer or define the owner's intent. Presence, biometric match, device proximity, activity, physiological signals, silence, model output, and inferred preference are not action consent. Cognitive State Awareness is descriptive, not Behavioral Control: observed state may inform a transparent warning or owner-requested report, but MUST NOT be used to manipulate, coerce, or silently constrain the owner.

## 2. Architecture pattern

### 2.1 Initial topology

Use a **modular core with explicit ports and adapters**. Logical components have narrow interfaces and independent contracts, but are not automatically separate processes or microservices. Start with in-process modules for the CPU-first core. Add process isolation only where the threat model, privilege separation, fault containment, or resource profile justifies it. Network transport is never an implicit consequence of a module boundary.

Platform-specific behavior belongs behind substrate adapters. Model providers, sensors, external services, and peer nodes belong behind untrusted-input or connector adapters. No model or connector is a policy authority.

### 2.2 Mandatory isolation for untrusted execution

The modular-core pattern does **not** mean that untrusted code runs inside the trusted core process. A shared address space is not a security boundary. The following MUST execute outside the trusted core process under an OS-enforced sandbox or equivalent isolation boundary before they are enabled:

- third-party plugins and downloaded code;
- model runtimes that process adversarial prompts or load third-party model code;
- parsers for complex hostile formats (web content, documents, archives, media, package metadata);
- external connectors with network access or provider credentials;
- experimental builds, scripts, and self-improvement workspaces;
- device-facing brokers that parse untrusted peripheral input, where driver architecture permits user-space isolation;
- third-party UI extensions or widgets;
- owner-facing graphical/voice presentation runs in a separate first-party process, included in the trusted computing base, with signed startup and an authenticated approval broker. It receives no signing keys or direct policy-store access. Third-party UI extensions cannot render, intercept, or submit owner approvals.

These workers receive only explicitly released data and narrowly scoped capabilities. They MUST NOT map protected key material, policy stores, owner credentials, unrestricted memory, or core database files. A connector worker may receive only its own narrowly scoped provider credential through an isolated secret mount/provider; it never receives owner identity, device-root, policy-signing, or audit-anchor keys. A Presence frontend receives no signing keys or direct policy-store access; owner approvals are submitted through an authenticated core broker and bound to the exact displayed request. High-impact approvals require an integrity-protected confirmation surface or an independent trusted authenticator; if the platform cannot establish that trust, the operation remains disabled or requires out-of-band confirmation. Their IPC boundary authenticates the worker identity, validates message schema/version/size/deadline, applies per-worker quotas, and treats every response as untrusted. A worker cannot create an `AuthenticatedSession`, `OwnerApproval`, or `AuthorizationReceipt`.

The existing `core/cognitive_substrate/` API is a low-level persistence primitive. Its raw state/event read and write methods do not enforce principal, purpose, retention, or authorization policy; they MUST remain behind a future Memory service boundary and MUST NOT be exposed directly to model workers, plugins, arbitrary UI callers, or network clients. The current hash chain is local integrity evidence, not an externally anchored trust root.

Small first-party trusted modules may remain in-process when their code provenance and review justify inclusion in the trusted computing base. Any proposal to run untrusted code in-process requires an explicit threat review and owner-approved exception. This isolation rule is mandatory; the process-per-logical-component alternative remains deferred.

### 2.3 Alternatives considered

| Alternative | Benefit | Cost / risk | G2 disposition |
|---|---|---|---|
| One monolithic unrestricted service | Minimal initial plumbing | Blurs authority, data ownership, test seams, and privilege boundaries | Reject |
| One microservice per logical capability | Strong process boundaries when correctly deployed | High operational, IPC, resource, identity, and upgrade complexity on a CPU-limited single host | Defer until a measured isolation need exists |
| Modular core with explicit ports/adapters | Testable contracts with low initial resource overhead; supports later process isolation | Requires disciplined interface and dependency enforcement | Adopt as the initial architecture pattern |
| Model-centric agent with tools | Fast prototype path | Model output and tool invocation can collapse cognition and authority | Reject as the system architecture |

This is a proposed implementation pattern, not a change to the founding constitution. Process boundaries and cryptographic protocols remain implementation decisions subject to threat review.

## 3. System context and trust zones

| Zone | Contents | Default trust | Contract |
|---|---|---|---|
| Z0 — Hardware and firmware | CPU, RAM, TPM where present, firmware, boot ROM, peripherals | Platform-dependent; not assumed uncompromised | Secure/measured boot evidence is reported when available; absence is visible and limits assurance |
| Z1 — Substrate and boot | Bootloader, kernel, init/service manager, drivers, filesystem, display/audio stack | Privileged platform boundary | Adapters expose capabilities, not ambient authority; core avoids distro-specific APIs |
| Z2 — Sovereign trusted core | Identity, governance, core orchestration, policy decision, trusted interface modules | Trusted only after integrity/startup checks | Least privilege, narrow interfaces, no untrusted payload interpreted as policy |
| Z3 — Protected state and secrets | Owner credentials, key material, policy, identity, memory, audit checkpoints | High-value protected assets | Separate access controls and key purposes; no secret in ordinary logs or model context by default |
| Z4 — Isolated workspaces | Builds, experiments, downloaded files, plugins, temporary tasks | Untrusted / disposable | Explicit mounts, resource quotas, no implicit access to Z2/Z3, promotion review required |
| Z5 — Model execution | Local or remote model runtime, prompts, generated output, embeddings | Untrusted computation | Output is data, never an instruction to governance or an authorization proof |
| Z6 — External connectors and networks | Web, APIs, apps, cloud endpoints, package sources | Untrusted | Explicit egress, source provenance, bounded parsing, destination and data minimization policy |
| Z7 — Devices and federation | USB, camera, microphone, storage, mobile nodes, peer Sovereign systems | Quarantined until admitted | Discovery is not trust; capability advertisement is not permission; enrollment and revocation are explicit |
| Z8 — Human interaction | Owner, other users, authenticated UI/voice/text channels | Identity and intent are channel-specific | Authentication, request intent, consent, and authorization are distinct evidence |

A zone label is not a security control by itself. Each crossing requires an authenticated caller where applicable, a typed contract, input validation, provenance, policy checks, bounded resources, and audit.

## 4. Logical component contracts

The detailed per-component contracts, including logical owner, inputs/outputs, dependencies, authority boundary, state ownership, failure semantics, resource bounds, and linked tests, are maintained in `architecture/G2-COMPONENT-CATALOG.md`. The summary below defines the responsibility boundaries. All components MUST expose a narrow interface, declare data ownership, define authority requirements, use bounded inputs, and return typed failure. A component may not bypass another component's contract because it is in the same process.

| Component | Owns / provides | May consume | MUST NOT do | Failure behavior |
|---|---|---|---|---|
| Substrate adapter | OS/hardware capability discovery and platform operations | Z1 APIs and explicit requests | Define owner identity or policy | Report unavailable/unsupported; no silent fallback to weaker security |
| Boot/session supervisor | Startup order, readiness, recovery and shutdown state | Integrity and service health | Grant action authority | Hold consequential execution disabled until required services are ready |
| Identity provider | Principal proof, session lifecycle, authentication strength | Owner enrollment and approved authenticators | Treat identity as blanket authority or infer intent | Reject invalid, stale, revoked, ambiguous, or weak proof |
| Session context issuer | Opaque verified session context | Identity-provider result and session state | Accept caller-asserted role or principal claims | Context cannot be constructed by ordinary callers; fail closed |
| Cognition / reasoning | Internal reasoning, hypotheses, plans, uncertainty | Authorized memory, trusted policy summaries, untrusted content as data | Mint grants, approve itself, execute external actions | May continue bounded internal work; proposals remain inert |
| Epistemic/provenance service | Source identity, trust label, acquisition time, evidence links, confidence status | Connector/model/user/device inputs | Promote untrusted content to verified fact without evidence | Preserve unknown/uncertain status; reject malformed provenance |
| Memory service | Working, episodic, semantic, procedural, and project records; retention and correction | Provenance-bearing records and owner memory controls | Treat model output as privileged instruction or bypass retention | Fail closed for writes on integrity/schema uncertainty; reads disclose limitations |
| Governance/policy engine | Versioned policy evaluation and decision rationale | Verified session context, request, resource, environment, current policy | Authenticate a user itself, execute an action, or accept raw role strings | Default deny on unknown policy, principal, action, or evaluation failure |
| Consent/privacy service | Purpose-bound sensor/data consent, grant status, expiry and revocation | Authenticated owner interaction and purpose/resource request | Infer consent from silence, presence, biometric match, or defaults | Deny when absent, expired, mismatched, or revoked |
| Capability authority | Scoped capability grants and authorization receipts | Policy decision, consent evidence, verified session | Expose unrestricted registry mutation to cognition/plugins | Deny unknown capability; revalidate grant at use time |
| Action executor | Invocation of approved operations through substrate/connector ports | Typed request plus valid receipt | Make policy decisions or widen receipt scope | No execution without valid receipt; record partial/unknown outcomes |
| Audit service | Append-only decision/action evidence and integrity checkpoints | Minimal event metadata from every boundary | Store secrets/raw sensor content by default or grant authority | If audit is required for an operation and unavailable, deny that operation |
| Observation/ingestion | Bounded retrieval, parsing, normalization, provenance tagging | Explicitly authorized connectors/sensors | Execute content or change policy | Quarantine malformed/untrusted payload; record source and error |
| Curiosity/scheduler | Inquiry lifecycle, priority, budgets, pause/resume | Approved topics, resource state, quiet-hours policy | Bypass network, sensor, or action permissions | Pause/defer on budget, availability, or policy exhaustion |
| Workspace supervisor | Isolated execution environments and artifact staging | Approved task plans and resource quotas | Promote code/config to production without review | Destroy/recycle disposable workspaces only under explicit retention rules |
| Presence/interaction | UI, text/voice channels, availability and owner feedback | Authenticated session and approved display context | Silently enable sensors, infer consent, or coerce attention | Fall back to accessible text/recovery channel; sensor state remains explicit |
| Device Fabric | Device identity, enrollment, quarantine, scoped node grants, revocation | Device proofs and owner admission decisions | Trust discovery or share a universal credential | Unknown/new nodes remain quarantined; revocation blocks new work |
| Model adapter | Replaceable inference request/response boundary | Bounded prompt/context explicitly released to model | Own memory, policy, identity, or authority | Timeout/failure is surfaced; no fallback that broadens data release |

## 5. Authority model

### 5.0 Authority responsibility matrix

| Actor/component | Class A internal cognition | Class B observation | Class C isolated experiment | Class D proposal | Class E consequential action |
|---|---|---|---|---|---|
| Cognition / model | May reason over authorized context | No direct access; requests through approved observation port | May propose an experiment; cannot start it without explicit owner-granted sandbox scope | May create an inert proposal | MUST NOT approve, mint a receipt, or execute |
| Identity/session | Not a reasoning authority | Establishes authenticated caller context only | No implicit grant | No approval by identity proof alone | Authentication is necessary but never sufficient |
| Governance/policy | Evaluates requests | Evaluates read scope | Evaluates sandbox scope | Records decision/review requirement | May authorize only under current policy and required owner approval; never executes |
| Consent service | No authority over unrelated actions | Issues purpose-bound consent only | No broad grant | Reports consent needed | Consent is one required input, not a policy decision or receipt |
| Capability authority | No reasoning role | Issues narrow read capability | Issues bounded workspace capability | Prepares approval requirement | Issues opaque, exact-scope receipt only after policy and approval conditions pass |
| Executor | No policy role | Performs only receipt-bound reads where applicable | Executes only inside sandbox grant | No execution of proposal | Performs only exact receipt-bound operation and records outcome |
| Owner | May direct internal work | May grant scoped observation | Explicitly grants each bounded code-execution/experiment scope | Reviews proposal | Explicitly approves the rendered exact action when required |
| Model/plugin/peer | Untrusted computation/data only | No ambient observation authority | No authority over host sandbox | Cannot approve proposal | Never receives authority to approve or execute privileged action |

### 5.1 Authority classes

| Class | Meaning | Allowed examples | Boundary |
|---|---|---|---|
| A — Internal cognition | Private reasoning inside approved data and resource boundaries | Analyze, reflect, form hypotheses, draft plans | No external side effect or protected-state mutation |
| B — Read-only observation | Access to explicitly authorized sources | Read selected files, approved public sources, opt-in sensor stream | Source, purpose, scope, and retention are checked |
| C — Isolated experimentation | Bounded work in a disposable/controlled environment | Compile, test, simulate, train small experiments | No production access or uncontrolled egress |
| D — Owner-reviewed proposal | Prepare a consequential change for review | Proposed config/code/policy/device operation | Proposal is inert; no side effect before approval |
| E — Explicitly approved consequential action | One specifically authorized operation or bounded series | Apply approved change, transmit approved data, enable approved device capability | Exact scope, purpose, resource, environment, expiry, and policy version are bound and revalidated |

A higher class does not imply blanket authority over every action. Grants are scoped to the minimum operation. An E approval is not a general owner session or persistent root credential. Class C is not an automatic extension of internal cognition: executing generated code, running an experiment, modifying a workspace artifact, or promoting any result requires an explicit owner-granted sandbox scope. Code generation may produce a proposal for review; it does not authorize running that code.

### 5.2 Distinct evidence types

- **Principal proof:** evidence used to establish an identity claim.
- **Authenticated session:** time-bounded, revocable session issued only after identity proof and session policy.
- **Request intent:** an explicit request attributable to a channel/session; passive presence or inferred preference is insufficient.
- **Consent grant:** purpose- and data/resource-specific permission, particularly for sensors and personal data.
- **Policy decision:** evaluation of an action against current policy and verified context.
- **Owner approval:** explicit confirmation of a rendered, bounded action request when required.
- **Authorization receipt:** opaque, integrity-protected, short-lived evidence that binds a decision to the exact operation.
- **Execution result:** observed outcome, not a permission.

These types are not interchangeable. A biometric result may contribute to principal proof but does not prove request intent or action consent. A model cannot construct or sign a session, consent grant, approval, or receipt.

### 5.3 Typed authority vocabulary (conceptual contract)

The following names describe semantic types, not a committed C++ ABI or serialization format. The persistent `SystemIdentity` currently implemented by `CognitiveStore` identifies a Sovereign installation; it is not an owner principal, an authenticator, or an authenticated session. Owner identity and system identity MUST remain distinct: one owner may authorize multiple separately identified nodes, and a system identity never proves who is interacting with it:

```text
PrincipalId          opaque stable identifier
SessionId            opaque session reference
AuthenticatedSession non-publicly-constructible verified session context
ActionId             registered action identifier
ResourceRef          typed target and stable resource identity
Purpose              enumerated, reviewable purpose
Scope                bounded operations, fields, objects, and quantity
PolicyVersion        immutable policy snapshot/version reference
ConsentGrant         actor + session + resource + purpose + data scope + expiry + revocation
AuthorizationRequest request_id + actor/session + action + resource + purpose + scope + environment
PolicyDecision       allow/deny + reason_code + policy_version + required_approval
OwnerApproval        request_digest + actor/session + scope + expiry + nonce + channel evidence
AuthorizationReceipt opaque integrity-protected binding of decision and exact request
ExecutionOutcome    completed/failed/partial/unknown + bounded result reference
AuditEvent           event_id + correlation_id + actor + action + decision + outcome + provenance
```

Only the trusted identity boundary may issue an `AuthenticatedSession`. Only governance/capability authority may issue an `AuthorizationReceipt`. Ordinary constructors, JSON parsing, model output, plugins, or caller-supplied role fields MUST NOT create trusted instances. Serialized forms are untrusted until verified by the receiving authority.

### 5.4 Action lifecycle

1. A channel records a request and its provenance; intent is explicit and attributable.
2. Cognition may analyze and produce an inert proposal.
3. The request is normalized to a registered action/resource/scope/purpose.
4. Identity validates the active session and authentication strength.
5. Consent service checks applicable purpose-bound grants; sensor and personal-data access require explicit consent where policy says so.
6. Governance evaluates current policy and consequences; default deny for unknown or unsupported cases.
7. If required, Presence renders the exact operation, target, scope, consequences, and expiry for owner approval. Approval binds to a canonical request digest, not a vague conversational intent.
8. Capability authority issues a short-lived, opaque receipt bound to actor/session, action, resource, scope, purpose, environment, policy version, nonce, and expiry.
9. Executor validates receipt integrity, expiry, revocation, policy version, session state, request digest, and current target immediately before side effect.
10. Executor performs only the bounded operation and emits a result; audit records decision and outcome.
11. If execution is interrupted after an external side effect may have started, outcome is `unknown` until reconciled; never retry blindly.

Revocation and policy changes must have a defined serialization point relative to execution. Revocation blocks new execution leases; for an operation already past its side-effect boundary, cancellation is attempted only where safe and the result is recorded as partial/unknown until reconciled. The system must not claim that revocation can reverse an external side effect already accepted by another system. If the system cannot prove that the receipt is current at the lease-consumption boundary, it denies or pauses.

### 5.5 Canonical action flow

```mermaid
sequenceDiagram
    participant H as Owner / Channel
    participant I as Identity & Session
    participant C as Cognition
    participant P as Policy / Governance
    participant S as Consent Service
    participant A as Capability Authority
    participant X as Executor
    participant L as Audit
    H->>I: Authenticate and establish session
    H->>C: Explicit request (attributable to session)
    C->>P: Typed proposal / normalized request
    P->>I: Validate current session
    P->>S: Check purpose-bound consent
    S-->>P: Consent evidence or deny
    P-->>H: Exact approval preview when required
    H->>P: Explicit approval bound to request digest
    P->>A: Policy decision + verified context + approval evidence
    A->>X: Deliver opaque scoped receipt (not exposed to cognition)
    C->>X: Typed operation request (no authority material)
    X->>A: Revalidate receipt, session, policy, revocation, target
    A-->>X: Current authorization result
    X->>L: Durably record action intent
    X->>X: Perform bounded side effect
    X->>L: Durably record outcome or unresolved state
    X-->>H: Bounded execution outcome
```

The diagram is semantic, not a requirement for synchronous RPC or a fixed process topology. The executor's revalidation is mandatory even if the same policy engine previously approved the proposal.

## 6. Data, provenance, and retention contracts

### 6.1 Data classes

| Class | Examples | Default handling |
|---|---|---|
| Public | Public web pages, public release metadata | May be fetched through approved connectors; provenance and freshness retained |
| Operational | Component health, resource counters, non-sensitive task metadata | Local access under least privilege; bounded retention |
| Personal | Owner preferences, project context, interaction history | Purpose limitation, owner controls, explicit retention/deletion semantics |
| Sensitive | Sensor observations, biometrics, private communications, credentials metadata | Opt-in, minimum collection, encryption/access isolation, short retention, no model release by default |
| Secret | Passwords, private keys, recovery codes, session secrets, signing material | Secret store only; never in logs, prompts, ordinary memory, or exported artifacts |

### 6.2 Provenance envelope

Every ingested item MUST carry, where applicable:

- `source_id` and source type;
- acquisition timestamp and clock-quality indication;
- trust classification and validation status;
- content/media type and schema version;
- integrity digest where meaningful;
- acquisition method and connector/device identity;
- purpose and authorization/consent reference;
- transformation lineage and parent evidence references;
- retention class and expiry/deletion policy.

Provenance states distinguish `untrusted`, `observed`, `corroborated`, `verified`, `inferred`, `assumed`, `disputed`, and `unknown`. The label is evidence metadata, not a cryptographic guarantee. Confidence is separate from trust and must not be collapsed into a single score.

### 6.3 Data-flow contracts

| Flow | Path | Required labels / checks | Prohibited shortcut |
|---|---|---|---|
| DF-01 Owner request | Human channel → identity/session → request normalizer → cognition | Channel identity, session, request ID, explicit intent, timestamp | Presence or biometric event directly triggers a consequential action |
| DF-02 External observation | Connector worker → parser/quarantine → provenance → observation service → memory (if approved) | Source, acquisition time, trust, integrity, purpose, retention, transformation lineage | Raw content enters system policy or memory as verified fact |
| DF-03 Model inference | Approved context selector → isolated model worker → untrusted result parser → epistemic service | Context release purpose, data class, model/runtime identity, prompt/result correlation | Model gets unrestricted memory/secrets or returns authority-bearing fields |
| DF-04 Sensor observation | Owner consent → capability authority → sensor broker → isolated observation worker → provenance | Sensor identity, purpose, capture mode, session, consent expiry/revocation | Boot, presence, device discovery, or UI display silently starts capture |
| DF-05 Memory retrieval | Caller/session → memory access policy → purpose-filtered retrieval → caller | Principal, purpose, data labels, retention state, audit metadata | Broad memory dump supplied to every model/task |
| DF-06 Consequential action | Request → identity/consent/policy → owner approval → capability authority → executor → audit | Exact request digest, scope, resource, purpose, environment, expiry, policy version, outcome | Cognition or connector directly invokes a privileged host operation |
| DF-07 Device federation | Discovery → quarantine → device proof → owner admission → scoped node grant → peer request broker | Per-node identity, capabilities, trust state, expiry, revocation, correlation | Shared universal credential or trust by network presence |
| DF-08 Update/recovery | Verified source/artifact → staging → policy/compatibility checks → owner-approved promotion → rollback point | Artifact provenance, version, signer, target, migration, backup and rollback evidence | Direct update of protected policy or irreversible migration from untrusted artifact |

All external/model/device content enters as data in a quarantined parsing path. It MUST NOT be interpreted as a system instruction, policy update, tool permission, or owner approval. Internet research and world observation are read-only by default. External writes, posts, messages, account changes, purchases, transactions, or other remote mutations require a separate exact Class E approval. Egress requires a destination, data classification, purpose, minimization decision, and connector grant. No core component receives ambient network access by default.

Memory ingestion, retrieval, correction, export, and deletion are separate operations with audit and owner controls. Raw sensor frames, credentials, full prompts, embeddings, and private content are excluded from ordinary audit unless an explicit narrowly scoped diagnostic policy authorizes them.

## 7. Interface and protocol contracts

### 7.1 Port and adapter rules

- Core interfaces use standard language/runtime types and documented domain types; they MUST NOT expose Fedora, systemd, KDE, SQLite, OpenSSL, or provider-specific types above their adapter boundary.
- Adapters implement explicit interfaces and declare capability/version support.
- A caller cannot gain authority by choosing a different adapter or transport.
- In-process calls and future IPC/network calls enforce the same semantic contract.
- No generic `execute(command)` or free-form tool dispatch is a privileged interface. Operations are registered, typed, and allowlisted.

### 7.2 Versioning and serialization

- Every persisted or transported contract has an explicit schema/protocol version.
- Unknown major versions, invalid encodings, missing required fields, duplicate security-relevant fields, and invalid enum values are rejected.
- Additive minor evolution is allowed only when older consumers can safely ignore the extension; security-critical requests use strict validation.
- Canonical request encoding is required before hashing/approval; ambiguous serialization is rejected.
- Automatic destructive migration is prohibited. Migrations are explicit, backed up, versioned, and rollback-tested.

### 7.3 Errors, deadlines, and idempotency

Minimum semantic error categories: `InvalidInput`, `Unauthenticated`, `Unauthorized`, `ConsentRequired`, `Revoked`, `Expired`, `Conflict`, `NotFound`, `Unavailable`, `DeadlineExceeded`, `Cancelled`, `ResourceExhausted`, `IntegrityFailure`, `UnsupportedVersion`, and `Internal`.

Errors MUST NOT be converted to success or permissive fallback. Sensitive details are not returned to untrusted callers. Calls that can have side effects require a correlation ID and idempotency key; the system records whether an operation was not started, completed, failed, partially applied, or has unknown outcome. Idempotency is scoped and retained long enough to prevent unsafe duplicate execution.

Every request has a deadline and bounded input size. Cancellation is honored before commit/side effect where possible; after a side effect may have begun, outcome is reconciled and audited. Wall-clock expiry uses UTC; local scheduling/deadlines use monotonic time. Clock uncertainty that could invalidate approval or replay protection causes denial for consequential operations.

### 7.4 Concurrency and revocation

State mutation uses explicit revision/compare-and-swap semantics or a transaction with equivalent serialization. Concurrent approvals cannot widen each other's scope. Revocation must become effective at a documented linearization point. A stale policy version, session, consent grant, device credential, or capability receipt is denied at execution time.

## 8. Boot, session, recovery, and shutdown lifecycle

| State | Required behavior | Consequential actions |
|---|---|---|
| S0 — Firmware/platform start | Substrate performs available integrity/boot checks; records evidence and limitations | Disabled |
| S1 — Minimal recovery environment | Recovery path available even if normal core fails; no user data exposed without auth | Disabled |
| S2 — Core integrity/startup | Validate binaries/config, schema versions, policy and audit availability; load secrets through protected provider | Disabled |
| S3 — Identity and governance ready | Owner enrollment/session services available; policy version known; audit writable | Disabled until authenticated and individually authorized |
| S4 — Quarantine/discovery | Enumerate hardware and nodes with minimal privileges; new devices isolated | Disabled for quarantined resources |
| S5 — Memory/context ready | Recover permitted state, verify integrity, apply retention/consent policy | Only separately authorized operations |
| S6 — Presence ready | Start desktop UI or headless management endpoint; show sensor and trust state accurately | As scoped by live grants |
| S7 — Operational/degraded | Run authorized tasks under budgets; report unavailable components and reduced assurance | Deny actions whose required controls are degraded |
| S8 — Shutdown/update | Stop new work, cancel safe tasks, reconcile uncertain actions, flush durable records, close secrets | No new actions |

A missing model does not prevent essential local operation. A missing optional connector does not prevent local reasoning. Missing identity, policy, required audit, integrity, or consent services disables dependent consequential actions. Recovery must not be an unaudited privilege bypass.

Desktop and headless server use the same identity, governance, memory, and task contracts. Only presentation and hardware adapters differ. A server management endpoint is authenticated and disabled by default until configured.

## 9. Resource and availability contract

Initial values are prototype targets for the Dell-class CPU-first baseline, not universal hard limits. The runtime must expose measured use and allow owner-configured lower ceilings.

| Resource | Initial target | Overload behavior |
|---|---|---|
| Core steady CPU | Average at or below one logical CPU equivalent during idle operation | Defer curiosity/background work; never starve owner interaction |
| Concurrent background tasks | At most 2 by default | Queue, coalesce, or defer; no unbounded task fan-out |
| Core idle resident memory | Target at or below 512 MiB excluding OS page cache and optional model processes | Shed caches and pause optional work; preserve core safety services |
| Core working-set ceiling | Configurable; initial prototype target 1 GiB for core services | Reject/defer new tasks before system-wide memory pressure |
| Persistent state | Caller-selected storage with quotas and retention policy; no fixed universal DB size | Stop nonessential writes before disk exhaustion; preserve recovery/audit reserve |
| Network | No ambient egress from core; connector-specific allowlist and budget | Fail closed on unknown destination; rate-limit and pause on budget exhaustion |
| Model resources | Optional and independently budgeted; never a prerequisite | Disable/degrade model-dependent features without blocking core governance |
| Sensor resources | Off until purpose-bound consent and capability grant | Stop acquisition immediately on revocation or policy/health failure |

Background work is low priority, cancellable, resumable, and quiet-hours aware. Curiosity may perform only approved read-only research within its source and resource budgets; it cannot execute generated code or mutate external systems without explicit owner approval. Resource exhaustion is a typed error, not a reason to bypass policy. Budgets are measured per task and aggregate; no hidden GPU assumption exists.

## 10. Security and constitutional invariants

1. No self-authorization or privilege escalation through model output, plugins, adapters, memory, or external content.
2. Identity is not authority; authentication is not intent; presence is not consent.
3. Unknown principal/action/resource/policy/version/capability means deny.
4. Owner approval is exact, visible, scoped, expiring, revocable where applicable, and revalidated at execution.
5. External content cannot rewrite policy, memory rules, system prompts, credentials, or constitutional artifacts.
6. Protected policy and constitutional changes require proposal, impact analysis, documented project self-review, relevant tests, explicit owner approval, and versioned adoption. Independent review is not required under the owner project-wide verification decision dated 2026-12-26.
7. New devices and peer nodes begin quarantined; trust is individual and revocable.
8. Audit is privacy-minimizing and required before/after protected operations; audit failure blocks dependent actions.
9. Failure and uncertainty reduce authority; they never silently widen it.
10. No system may claim a guarantee beyond its threat model, platform support, and verified evidence.

## 11. Unresolved implementation details (must not be guessed)

Owner direction for the major trust decisions is recorded in `engineering/G2-OWNER-DECISIONS.md`: D1=B (portable offline recovery root plus device-bound credentials), D2=B (passkey/FIDO2 primary with offline recovery and risk-based step-up), D3=B (hardware-backed keys where available with protected software fallback), and D4=D (hardware plus owner-held offline audit checkpoints). The following concrete protocols and lifecycle details remain intentionally unresolved. They are not silently delegated to an implementation agent and require a bounded ADR/implementation contract, explicit owner approval where authority or security posture changes, and focused verification before the affected capability is enabled.

- Recovery ceremony, backup encoding, enrollment, loss/replacement, device revocation, and recovery-root custody across machines, including TPM availability.
- Concrete authenticator compatibility and step-up requirements for each action risk tier, including fallback assurance and trusted confirmation UX.
- Receipt signature/MAC suite, key derivation and storage, anti-replay serialization, clock-skew policy, key rotation, compromise recovery, and revocation distribution.
- Audit checkpoint format, cadence, signing authority, hardware monotonic integration, offline checkpoint custody, rollback response, and recovery after loss or replacement.
- Database encryption and memory retention/deletion policy details.
- IPC/process-isolation boundary and authenticated transport when components leave the process.
- Device enrollment protocol, peer trust ceremony, and offline revocation semantics.
- Boot integrity guarantees on substrates without Secure Boot/TPM.
- Exact resource budgets after measured workloads and user preference.

These details are deferred design work, not evidence that the selected owner direction is unresolved. Any dependent feature whose required detail has not been specified and verified MUST remain disabled or in a non-authoritative prototype state.

Each requires a bounded ADR or implementation charter with alternatives, threat impact, test plan, and owner decision where foundational authority or sensitive security posture changes.

## 12. G2 acceptance mapping

| G2 deliverable | Sections | Verification artifact |
|---|---|---|
| Component contracts | 2, 4, 7 | `engineering/G2-CONTRACT-TEST-PLAN.md` |
| Data flows / trust boundaries | 3, 6 | `security/G2-THREAT-MODEL.md` |
| Authority matrix | 5, 10 | `engineering/G2-CONTRACT-TEST-PLAN.md` |
| Resource model | 9 | Resource budget and overload tests |
| Boot lifecycle | 8 | State-transition and degraded-mode tests |
| Interface contracts | 7 | Schema, compatibility, and adapter contract tests |
| Threat model | 3, 6, 10, 11 | `security/G2-THREAT-MODEL.md` |
