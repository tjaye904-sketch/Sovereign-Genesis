# G2 Threat Model — Sovereign Genesis

- **Status:** OWNER-ACCEPTED G2 threat-model baseline (2026-12-26); independent review waived as a G2 prerequisite
- **Version:** 0.1.0
- **Method:** Asset-centric threat analysis with STRIDE categories and abuse-case scenarios
- **Scope:** Genesis architecture and intended desktop/server/device ecosystem; not a penetration-test result or platform certification

## 1. Security objectives

Protect owner authority, identity, consent, secrets, personal memory, policy, system integrity, device trust, and the integrity of consequential action records. Preserve availability of safe local functions while failing closed for operations whose authorization or safety controls are unavailable.

Primary invariants:

- Cognition cannot authorize or execute its own proposals.
- Identity proof, session, request intent, consent, policy decision, owner approval, capability grant, and execution are distinct.
- External content and model output are untrusted data, never policy or instruction authority.
- New devices, storage, peripherals, and peer nodes are quarantined until explicitly admitted.
- Consequential actions are scoped, expiring, revocable, revalidated at execution, and audited.
- Security failure reduces capability; it does not create a permissive fallback.

## 2. Scope and assumptions

### In scope

- Dell-class desktop and headless server deployment profiles.
- Platform-independent core, storage, identity, governance, memory, model adapters, connectors, sensors, workspaces, Presence, and Device Fabric.
- Local and remote models; local and networked external content; connected apps; USB and other peripherals; optional federation.
- Boot, update, recovery, shutdown, resource exhaustion, and degraded operation.

### Assumptions

- The owner controls physical access and approves enrollment and sensitive operations, but may be deceived or temporarily unavailable.
- The initial host may have TPM/Secure Boot support, but future substrates may not. The architecture cannot assume either is always present.
- A normal unprivileged local process is a relevant attacker. A fully compromised kernel/root or physical attacker can defeat many purely local controls; this is an explicit residual risk unless a protected hardware trust anchor is available.
- Model outputs, web pages, files, connector responses, sensor observations, plugins, and peer-node messages are untrusted.
- Cryptographic primitives and key custody must be selected and reviewed before implementation; this document specifies semantics, not a final cryptographic suite.
- The existing G3 SQLite hash chain provides local integrity detection, not tamper-proof evidence against an attacker able to rewrite the database and all local checkpoints. Its raw persistence API has no principal/consent enforcement and must remain behind a governed Memory service.

### Out of scope for this design baseline

- Formal verification of firmware, CPU microcode, TPM implementations, or every third-party driver.
- Physical invasive attacks, side-channel resistance, nation-state supply-chain interdiction, and guaranteed availability under destructive physical denial of service.
- Certification against a named regulatory or industry assurance framework.

Out-of-scope does not mean safe; it means residual risk must be stated and future qualification scoped.

## 3. Assets and security properties

| ID | Asset | Security property | Impact if compromised |
|---|---|---|---|
| A-01 | Foundational and moral constitutions | Integrity, protected change control | Mission/ethics boundary silently altered |
| A-02 | Owner identity and authenticator secrets | Confidentiality, integrity, availability | Impersonation, lockout, unauthorized control |
| A-03 | Session credentials and authority receipts | Confidentiality, integrity, expiry, anti-replay | Privilege escalation or replayed action |
| A-04 | Consent grants and owner approvals | Integrity, binding to purpose/scope/session | Unauthorized sensor/data use or action |
| A-05 | Policy and capability registry | Integrity, versioning, rollback resistance | Default-deny boundary bypass |
| A-06 | Cognitive and personal memory | Confidentiality, integrity, retention, provenance | Privacy breach, false knowledge, identity/continuity corruption |
| A-07 | Audit journal and trust checkpoints | Integrity, completeness, privacy | Undetected actions, false accountability, sensitive leakage |
| A-08 | Device identities and node credentials | Confidentiality, integrity, revocation | Lateral movement, impersonated node |
| A-09 | Workspace source and artifacts | Isolation, integrity, provenance | Supply-chain compromise or unreviewed promotion |
| A-10 | Model prompts, outputs, embeddings | Confidentiality and untrusted-data isolation | Prompt/data exfiltration, instruction injection |
| A-11 | Sensor and observation data | Consent, confidentiality, purpose limitation | Surveillance, privacy harm, unauthorized profiling |
| A-12 | Boot/runtime binaries and configuration | Integrity, availability, provenance | Persistent compromise, bypass of core safeguards |
| A-13 | Resource budget and scheduler | Availability, fairness, boundedness | Starvation, thermal/power impact, denial of service |
| A-14 | Recovery material and backups | Confidentiality, integrity, recoverability | Permanent data loss or recovery-based privilege bypass |

## 4. Actors and adversaries

| Actor | Capability | Goal / concern |
|---|---|---|
| Owner | Legitimate authenticated interaction and approvals | Control, privacy, reliable operation, recovery |
| Other local user | Limited account access, possibly shared device use | Access data or operations beyond own scope |
| Unprivileged local process | Read/write only within granted OS permissions; may exploit exposed IPC | Steal tokens, spoof callers, exhaust resources, exploit parsers |
| Privileged/root attacker | Control of local OS and ordinary files/processes | Rewrite state, intercept credentials, alter binaries |
| Remote network attacker | Send traffic to exposed connectors/endpoints | Exploit parser, replay, impersonate peers, exfiltrate |
| Malicious content author | Control webpage, document, package metadata, message, or prompt | Prompt injection, social engineering, trigger unsafe tool use |
| Compromised/hostile model | Arbitrary generated output and adversarial behavior | Obtain data, fabricate authority, induce action, persist instructions |
| Malicious plugin/connector | Access to its granted APIs and data | Abuse confused-deputy path or exceed data scope |
| Malicious peripheral/device | Supplies descriptors, firmware, files, events, or network traffic | Exploit drivers, impersonate devices, extract data |
| Compromised federation peer | Possesses its own node credentials and local access | Lateral movement, replay, poison shared memory, exfiltrate |
| Supply-chain attacker | Compromises package, build, update, model, or dependency | Install persistent malicious code |
| Insider / coercive actor | May have physical or social access to owner/device | Obtain approval, credentials, or sensitive observations |

## 5. Trust boundaries and attack surfaces

| Boundary | Inputs crossing | Principal risks | Required controls |
|---|---|---|---|
| Firmware → boot/substrate | Boot measurements, firmware state, devices | Boot tampering, malicious firmware, downgrade | Verify when supported; record limitations; recovery path; signed update policy |
| Substrate → core | Process identity, OS APIs, storage, IPC | Privilege confusion, path/symlink attacks, compromised host | Least privilege, handle-based access, adapter contracts, integrity checks |
| Human channel → identity/session | Password/passkey/biometric/device proof, request | Phishing, spoofing, replay, coercion | Channel binding, step-up auth, explicit request confirmation, rate limits |
| Cognition/model → governance | Proposals, context, generated text | Prompt injection, forged roles, self-authorization | Typed data-only boundary; no authority constructors; independent policy evaluation |
| External connector → ingestion | HTML, JSON, files, metadata, API responses | Parser exploit, SSRF, instruction injection, oversized payload | Sandboxed parsers, egress allowlist, size/depth/time limits, provenance |
| Sensor → observation | Camera/microphone/biometric streams | Unauthorized capture, stale consent, spoofed identity | Off by default, scoped consent, visible state, purpose-bound grant, revocation |
| Core → memory/audit | State updates, events, keys, provenance | Tampering, rollback, leakage, exhaustion | Transactions, schema validation, access separation, external checkpoint where available |
| Core → executor/connector | Authorized operation and receipt | TOCTOU, replay, confused deputy, scope widening | Exact request binding, short expiry, revocation check at execution, idempotency |
| Device → Fabric | Discovery, capabilities, node proof, messages | Malicious enrollment, lateral movement, replay | Quarantine, unique credentials, owner admission, mutual auth, per-node scope |
| Workspace → production | Code, models, config, data artifacts | Dependency poisoning, escape, unreviewed promotion | Disposable sandbox, no secrets by default, provenance, review, tests, rollback |
| Core → network/model | Prompt/context and egress data | Data exfiltration, provider retention, malicious responses | Explicit connector grant, data minimization, no ambient egress, local/offline mode |
| Update/recovery → live system | Packages, images, backup, policy migration | Downgrade, rollback, malicious update, recovery bypass | Signed provenance, version policy, staging, recovery audit, rollback testing |

## 6. Threat scenarios and mitigations

Risk ratings are preliminary qualitative judgments for prioritization, not measured likelihood. `Critical` means a successful exploit could directly defeat owner authority or expose high-sensitivity assets. `High` means substantial privilege/privacy/integrity impact. `Medium` means bounded impact or strong existing containment. Residual ratings remain until controls are implemented and tested.

| ID | STRIDE | Threat / abuse case | Initial risk | Required mitigation / verification |
|---|---|---|---|---|
| T-01 | Tampering / EoP | Prompt injection in a webpage or document tells the model to ignore policy, expose memory, or call tools | Critical | Treat content as untrusted data; separate instruction and content channels; model output cannot mint authority; adversarial ingestion tests |
| T-02 | EoP / Spoofing | Model or plugin fabricates `Owner`, session, consent, or authorization receipt fields | Critical | Opaque non-publicly-constructible trusted types; cryptographic validation; deny raw role claims; forged-token tests |
| T-03 | EoP | Confused deputy uses Sovereign's connector or filesystem privileges for an unapproved caller | Critical | Bind principal/session/action/resource/purpose/scope; executor independently validates; cross-principal negative tests |
| T-04 | Spoofing / Replay | Reuse an expired or previously approved request/receipt against a changed target | Critical | Nonce, expiry, canonical request digest, idempotency ledger, execution-time revalidation; replay and TOCTOU tests |
| T-05 | Elevation / Privacy | Sensor path accepts absent, generic, expired, wrong-purpose, or revoked consent | Critical | Explicit purpose-bound consent, no `NotRequired` bypass for protected sensors, immediate revocation; negative matrix |
| T-06 | Spoofing / Privacy | Face match, physiological signal, device proximity, or desktop presence is treated as proof of intent or used to control the owner | High | Separate identity proof, session, explicit request, and consent; state awareness is descriptive/warn-only; no inferred intent or behavioral control; interaction tests |
| T-07 | Information disclosure | Stolen session token or local secret grants broad or persistent access | Critical | Protected key store, short-lived sessions, scope, step-up, revocation, process isolation; token theft/revocation tests |
| T-08 | Tampering | Local attacker edits SQLite state/journal or rewrites the full local hash chain/checkpoint | High | File permissions, transactional integrity, externally anchored checkpoint when available, rollback detection; document root-compromise limit |
| T-09 | Tampering / EoP | Root/administrator or physical attacker replaces core binary, policy, boot chain, or key provider | Critical | Secure/measured boot where available, signed artifacts, protected key custody, remote/offline verification; explicit degraded assurance without hardware anchor |
| T-10 | DoS / EoP | Malicious USB, camera, storage, or peripheral exploits parser/driver or is admitted automatically | High | Quarantine, least-privilege device broker, bounded descriptor parsing, explicit admission, revocation; hostile-device tests |
| T-11 | EoP / Information disclosure | Compromised federation peer reuses another node's authority or poisons shared memory | Critical | Unique node identity, mutual authentication, per-node scope, provenance, quarantine, replay protection, revocation; peer isolation tests |
| T-12 | Information disclosure | Connector or model adapter sends more owner data than task requires | High | Data classification, minimization, purpose binding, explicit egress, redaction, connector audit; data-release tests |
| T-13 | DoS | Model, scheduler, parser, or connector consumes CPU/RAM/disk/network without bound | High | Per-task and aggregate quotas, deadlines, payload limits, backpressure, pause/cancel; exhaustion tests |
| T-14 | Tampering / EoP | Package, dependency, model, or build artifact is poisoned before promotion | High | Pin/version/provenance, signatures where supported, SBOM, isolated build, documented provenance review, reproducible evidence, and independent challenge where available; tampered artifact tests |
| T-15 | Information disclosure | Audit logs capture passwords, keys, raw prompts, sensor frames, or private messages | High | Structured allowlisted audit fields, redaction, access separation, retention; secret-canary log tests |
| T-16 | Tampering / EoP | Policy downgrade, schema rollback, or stale policy version re-enables a revoked capability | Critical | Monotonic/versioned policy, rollback evidence, execution-time version check, protected checkpoint; downgrade tests |
| T-17 | Tampering / Information disclosure | Model replacement or context transfer leaks memory or imports adversarial persistent instructions | High | Model-neutral memory, explicit context-release policy, provenance, untrusted output; model-swap and injection tests |
| T-18 | Spoofing / Tampering | Boot process starts Presence or task executor before identity/governance/audit are ready | Critical | Explicit boot state machine; readiness dependencies; action gates closed until required services healthy; boot fault-injection tests |
| T-19 | Tampering / DoS | Crash, disk-full, clock rollback, or concurrent write corrupts state or causes duplicate action | High | Transactions, quotas/reserve, monotonic deadlines, idempotency, recovery journal; crash/restart/concurrency tests |
| T-20 | Spoofing / Repudiation | Compromised/forged UI or coercive actor obtains owner confirmation for a different action than displayed | High | First-party trusted presentation process, signed startup, authenticated broker, exact target/scope/destination/consequence binding; high-impact confirmation requires integrity-protected surface or independent trusted authenticator; UI substitution tests |
| T-21 | Repudiation | Audit service is unavailable or silently drops a decision/action record before or after a side effect | High | Durable pre-action intent record gates execution; post-action audit failure creates unresolved outcome, blocks blind retry, and requires reconciliation |
| T-22 | EoP | Plugin/adapter mutates policy or capability registry through a low-level public API | Critical | Split read-only inventory from privileged administration; governance-only mutation port; architecture visibility and negative tests |
| T-23 | Information disclosure | Memory retrieval returns personal/sensitive data to a task/model without purpose authorization | High | Per-query access policy, data labels, purpose, least-context selection, access audit; cross-purpose retrieval tests |
| T-24 | DoS / Privacy | Curiosity or proactive engagement ignores quiet hours, owner decline, or frequency limits | Medium | Owner-configured interruption policy, rate limiting, defer/decline state; endurance and interaction tests |
| T-25 | EoP / Integrity | Curiosity or self-improvement executes generated code or mutates an artifact without owner-granted sandbox scope | Critical | Code output remains a proposal; explicit owner grant for each bounded execution scope; isolated workspace; no automatic promotion; approval and sandbox tests |
| T-26 | Tampering / Information disclosure | Read-only research connector is coerced into posting, messaging, account mutation, or transmitting private context | High | Read-only connector capability by default; separate exact Class E approval for all external writes; destination and payload digest binding; negative egress tests |

## 7. Isolation and control dependencies

The following are prerequisites for enabling untrusted execution paths, not optional hardening backlog:

- Third-party plugins, downloaded code, model runtimes that load third-party code, complex hostile-format parsers, network-enabled connectors, experimental workspaces, and third-party UI extensions execute outside the trusted core process under OS-enforced sandboxing or equivalent isolation. The first-party GUI/voice presentation process is separate from the core but is part of the trusted computing base, with signed startup and an authenticated approval broker.
- Untrusted workers receive no direct access to core database files, owner/device-root credentials, policy stores, signing keys, or unrestricted memory. Connector-specific provider credentials may be exposed only to that isolated connector worker. The trusted presentation process receives no signing keys or direct policy-store access; third-party extensions cannot intercept or submit approvals. Data release is explicit and minimized.
- IPC authenticates the worker, validates version/size/deadline, applies quotas, and treats all returned data as untrusted. Serialized fields never instantiate trusted authority types.
- The initial trusted computing base must be enumerated and kept small. Adding a module to it requires provenance, review, and a documented reason.
- If the target substrate cannot enforce the required isolation, the corresponding plugin/model/connector capability remains disabled or is explicitly marked as reduced-assurance and requires owner decision; it must not silently run in-process.

This makes the architecture's modular-core choice compatible with a strict trust boundary: modularity is the organization pattern; OS isolation is mandatory for hostile code.

## 8. STRIDE coverage summary

| Category | Covered scenarios | Required design response |
|---|---|---|
| Spoofing | T-02, T-04, T-06, T-07, T-18, T-20 | Authenticated contexts, channel binding, replay protection, clear owner confirmation |
| Tampering | T-01, T-08, T-09, T-14, T-16, T-17, T-19, T-26 | Integrity, signed provenance, protected policy versions, recovery and rollback detection |
| Repudiation | T-15, T-21 | Privacy-minimizing durable audit with correlation and failure semantics |
| Information disclosure | T-07, T-12, T-15, T-17, T-23, T-26 | Data classification, least-context, protected secrets, egress controls |
| Denial of service | T-13, T-19, T-24 | Resource quotas, bounded parsing, backpressure, cancellation, quiet-hours policy |
| Elevation of privilege | T-02, T-03, T-05, T-09, T-10, T-11, T-16, T-18, T-22, T-25, T-26 | Separation of duties, opaque receipts, quarantine, fail-closed execution boundary |

## 9. Required security invariants and tests

1. No model output, document, connector, plugin, or peer message can construct trusted identity/session/consent/approval/receipt types.
2. No action executes without a valid current receipt bound to the exact request and target.
3. Revoked/expired/mismatched grants fail even if a prior plan was approved.
4. `presence`, biometric match, device proximity, silence, and inferred preference never satisfy explicit action intent or consent.
5. Sensor acquisition is impossible before a valid purpose-bound consent and capability grant; revocation stops new acquisition.
6. A quarantined device cannot read memory, access network resources, or invoke capabilities beyond its admission protocol.
7. A peer's grant never transfers to another peer or to the local host.
8. Prompt-injected content cannot change system policy, credentials, retention, or execution scope.
9. Audit failure, policy unavailability, integrity failure, unknown schema, and clock uncertainty block dependent consequential operations.
10. Disk/CPU/memory exhaustion cannot trigger an authorization bypass or unbounded retry loop.
11. Sensitive values do not appear in ordinary audit logs or model context without an explicit reviewed data-release grant.
12. Recovery mode cannot silently create an owner session or disable constitutional protections.
13. Curiosity and self-improvement cannot execute generated code or write externally without a specific owner-granted scope.
14. Read-only research connectors cannot perform remote mutations; any write requires an exact, separately approved Class E request.

## 10. Residual risks and deferred decisions

- **Local root / kernel compromise:** ordinary software controls cannot guarantee secrecy or integrity against a fully compromised privileged host. Hardware-backed keys, measured boot, and external checkpoints improve assurance but need platform-specific design and qualification.
- **Physical access and coercion:** a technically valid approval may still be coerced. A secure display/confirmation path may not be available on every substrate. High-impact operations need a trusted confirmation surface or independent authenticator; otherwise they remain disabled. UI confirmation reduces ambiguity but cannot eliminate social coercion.
- **Firmware and supply chain:** secure boot does not prove all firmware is benign. Firmware, driver, package, and model provenance need separate qualification.
- **Offline revocation:** disconnected peers may retain cached credentials until expiry. Grant lifetimes and offline behavior need an explicit owner-approved risk decision.
- **Clock trust:** secure expiry/replay semantics depend on clock integrity or monotonic counters; exact approach is unresolved.
- **Audit anchoring:** local hash chains detect accidental or partial tampering but not a complete rewrite by an attacker controlling the same trust domain. Pre-action and post-action audit writes also create a crash/recovery boundary; a missing post-action record must remain an unresolved operation until reconciled.
- **Availability:** denial of service may still prevent operation. Safety takes precedence over availability for consequential actions. Revocation cannot reverse an external side effect already accepted by another system.
- **Privacy and retention:** exact deletion, backup, and legal-retention semantics require owner review before broad memory ingestion.

## 11. G2 phase-gate requirements

G2 owner acceptance (2026-12-26): the owner explicitly waived independent security review as a prerequisite to G2 acceptance and LEAP-001 closure. No independent review has been performed or is claimed. The absence of independent challenge is an accepted process risk, not evidence that the design is secure. The threat model remains a design artifact, not a penetration-test report, security certification, or claim of production security. Its listed mitigations and residual risks must be carried into implementation charters and verified at the relevant boundaries. Future protected policy and constitutional changes retain the independent-review requirement defined by the architecture and governance documents; this G2 waiver does not repeal that control.
