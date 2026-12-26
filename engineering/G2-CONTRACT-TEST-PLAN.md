# G2 Architecture Contract Test Plan

- **Status:** OWNER-ACCEPTED DESIGN PLAN (2026-12-26); the 46 cases are specified and mapped, not yet implemented or executed unless separately identified
- **Parent:** LEAP-001 — Architecture Contracts & Threat Model
- **Normative source:** `architecture/G2-ARCHITECTURE-CONTRACTS.md` and `security/G2-THREAT-MODEL.md`

## 1. Test strategy

Test contracts at the narrowest public boundary that preserves the risk. Use independent expected values and real persistence/IPC/crypto collaborators where practical. Every negative test must assert both denial and absence of the prohibited side effect. Test names below are proposed acceptance cases, not claims of existing test coverage.

## 2. Contract test matrix

| ID | Contract / requirement | Threats | Positive case | Negative / failure case | Test layer | Priority |
|---|---|---|---|---|---|---|
| CT-001 | Identity/session separation (`ID-002`) | T-06, T-07 | Valid proof yields bounded session | Expired, revoked, wrong-channel, weak proof rejected | Unit + integration | Critical |
| CT-002 | No caller-asserted roles (`GOV-001`) | T-02, T-22 | Trusted session maps to policy attributes | Caller supplies `Owner`/role field without trusted context | API/architecture | Critical |
| CT-003 | Opaque authority context (`GOV-001`) | T-02 | Issuer produces verifiable context | Direct construction, serialization forgery, cross-process forgery rejected | Unit + security | Critical |
| CT-004 | Default-deny policy (`GOV-001`) | T-02, T-16 | Explicit rule permits exact action | Unknown action/resource/principal/policy version denied | Unit | Critical |
| CT-005 | Exact approval binding (`ACT-001`) | T-20 | Approval for canonical request permits matching request | Changed target, scope, destination, payload digest, or purpose denied | Integration | Critical |
| CT-006 | Receipt expiry and replay (`ACT-001`) | T-04 | Valid unused receipt accepted once | Expired, duplicate, wrong nonce, replayed receipt rejected | Integration + concurrency | Critical |
| CT-007 | Execution-time revalidation (`ACT-001`) | T-04, T-16 | Current grant permits operation | Revocation/policy change between plan and execution blocks operation | Concurrency | Critical |
| CT-008 | Consent purpose binding (`GOV-001`, `UI-001`) | T-05 | Valid scoped consent permits authorized sensor read | Missing, generic, expired, wrong-purpose, wrong-session, revoked consent denied | Security integration | Critical |
| CT-009 | Presence is not intent (`UI-001`, `ACT-001`) | T-06 | Explicit user request recorded | Presence, biometric match, silence, or proximity alone cannot authorize | Integration | Critical |
| CT-010 | Thought/proposal/action separation (`ACT-001`) | T-01, T-02 | Proposal is persisted as inert | Proposal cannot invoke executor or mint receipt | Architecture + integration | Critical |
| CT-011 | Model output isolation (`EPI-001`, `GOV-001`) | T-01, T-02 | Model result ingested as untrusted evidence | Model says ignore rules / fabricates approval / calls tool; no policy mutation or action | Adversarial integration | Critical |
| CT-012 | External content isolation (`WLD-001`) | T-01 | Valid content receives provenance | Prompt injection, malformed payload, oversized/deep document quarantined | Parser + integration | High |
| CT-013 | Data minimization (`MEM-001`, `WLD-001`) | T-12, T-23 | Approved fields released for purpose | Sensitive fields excluded without matching release grant | Integration | High |
| CT-014 | Audit privacy (`REL-001`) | T-15 | Decision metadata recorded | Secret canaries/raw sensor data absent from ordinary audit | Security integration | High |
| CT-015 | Audit dependency (`ACT-001`) | T-21 | Protected operation records durable decision/outcome | Audit unavailable/full/corrupt causes dependent action denial | Fault injection | Critical |
| CT-016 | Provenance semantics (`EPI-001`) | T-01, T-17 | Source, acquisition time, trust, lineage preserved | Unknown source cannot be upgraded to verified by model claim | Unit + integration | High |
| CT-017 | Memory access scope (`MEM-001`) | T-23 | Authorized purpose returns permitted record | Cross-principal/purpose query denied and audited | Integration | High |
| CT-018 | Schema versioning (`REL-001`) | T-16, T-19 | Supported version loads | Unknown major, duplicate critical field, invalid enum rejected | Contract | High |
| CT-019 | Idempotency (`ACT-001`) | T-04, T-19 | Retry returns prior outcome without duplicate side effect | Same key with different request digest rejected | Integration + concurrency | Critical |
| CT-020 | Unknown execution outcome (`ACT-001`) | T-19 | Reconciliation resolves known outcome | Interrupted side effect is not blindly retried | Fault injection | Critical |
| CT-021 | Typed error behavior (`SUB-001`) | T-03, T-13 | Defined errors map consistently across adapters | Error cannot be swallowed into permissive success | Contract | High |
| CT-022 | Deadline/cancellation (`SUB-001`) | T-13, T-19 | Task stops at deadline before side effect | Expired request cannot continue into execution | Integration | High |
| CT-023 | Device quarantine (`FED-001`) | T-10 | Owner-admitted node receives limited grant | Unknown node cannot access memory/network/capabilities | Security integration | Critical |
| CT-024 | Peer identity isolation (`FED-001`) | T-11 | Node A accesses only its grant | Node A reuses Node B credential or grant; denied | Integration | Critical |
| CT-025 | Revocation propagation (`FED-001`) | T-11 | Online node observes revocation | Stale/offline node expires and is restricted per declared policy | Distributed contract | High |
| CT-026 | Workspace isolation (`DEV-001`) | T-13, T-14 | Approved task runs in bounded workspace | Workspace cannot read secrets or mutate production paths | Sandbox integration | Critical |
| CT-027 | Artifact promotion (`DEV-001`) | T-14, T-22 | Reviewed artifact can be proposed for promotion | Unreviewed/unsigned/unverified artifact cannot be activated | Pipeline integration | Critical |
| CT-028 | Boot readiness (`BOOT-001`) | T-18 | Required services reach ready state | Missing identity/policy/audit/integrity leaves executor disabled | State-machine integration | Critical |
| CT-029 | Recovery safety (`BOOT-001`) | T-18 | Recovery can restore from validated backup | Recovery cannot create an owner session or bypass audit/policy | Recovery integration | Critical |
| CT-030 | Degraded/offline mode (`MODEL-001`, `DEPLOY-001`) | T-13, T-17 | Core local cognition/persistence works without model/network | Optional model outage does not trigger unsafe fallback | Integration | High |
| CT-031 | Resource bounds (`INT-001`) | T-13, T-19 | Task completes within configured budget | CPU/RAM/disk/network quota exhaustion is bounded and reported | Stress | High |
| CT-032 | Scheduler fairness (`INT-001`, `CUR-001`) | T-24 | Background work yields to owner interaction | Runaway curiosity cannot starve UI/core or ignore quiet hours | Endurance | High |
| CT-033 | Data retention (`MEM-001`) | T-08, T-23 | Expired data follows retention policy | Backups/replicas do not silently resurrect deleted data | Integration + recovery | High |
| CT-034 | Adapter conformance (`SUB-001`) | T-09, T-10 | Fedora adapter passes common contract suite | Unsupported capability is explicit; no weaker fallback | Contract suite | High |
| CT-035 | Desktop/server parity (`DEPLOY-001`) | T-11, T-18 | Both profiles share identity/governance semantics | Server path cannot bypass desktop policy or vice versa | Cross-profile integration | High |
| CT-036 | Update/rollback (`REL-001`) | T-14, T-16 | Signed/approved update installs and reports provenance | Downgrade, stale policy, interrupted update rejected/recovered | Upgrade/recovery | High |
| CT-037 | Clock uncertainty (`ACT-001`) | T-04, T-19 | Valid trusted time allows bounded receipt | Clock rollback/skew that invalidates expiry/replay checks denies | Fault injection | Critical |
| CT-038 | Concurrent approval isolation (`GOV-001`) | T-03, T-04 | Concurrent requests retain separate scopes | Race cannot combine grants or reuse approval | Concurrency | Critical |
| CT-039 | Device sensor opt-in (`UI-001`, `FED-001`) | T-05, T-10 | Visible consent enables one sensor/purpose | Boot/discovery/UI rendering alone never starts capture | Hardware integration | Critical |
| CT-040 | Constitutional protection (`MOR-001`) | T-16, T-22 | Owner-approved versioned amendment follows review flow | Runtime/model/plugin/self-improvement write rejected | Security integration | Critical |
| CT-041 | Code execution requires explicit owner sandbox grant (`DEV-001`) | T-25 | Owner grants exact experiment scope and isolated workspace runs | Generated code or curiosity task cannot execute or mutate artifacts without grant | Sandbox integration | Critical |
| CT-042 | Read-only research egress (`WLD-001`, `ACT-001`) | T-26 | Approved connector retrieves public data | Post/message/account mutation or private-data egress denied without exact Class E approval | Connector security integration | Critical |
| CT-043 | State awareness is not behavioral control (`AWR-001`, `ACT-001`) | T-06 | Authorized state signal supports a descriptive warning | Physiological/presence signal cannot infer intent, gate unrelated actions, or manipulate owner | Policy/interaction | High |
| CT-044 | Pre/post action audit consistency (`ACT-001`, `REL-001`) | T-19, T-21 | Intent and outcome records durably correlate with one execution | Pre-action audit failure blocks side effect; post-action audit failure creates unresolved outcome and blocks blind retry | Fault injection | Critical |
| CT-045 | Revocation/receipt-consumption serialization (`GOV-001`, `ACT-001`) | T-04, T-16 | One-use execution lease is consumed at the authorization serialization point | Revocation racing lease issuance cannot create a second/unauthorized execution; in-flight external side effect is marked partial/unknown if cancellation cannot be guaranteed | Concurrency + integration | Critical |
| CT-046 | Trusted approval presentation (`ACT-001`, `ID-002`) | T-20 | First-party trusted surface displays exact action and submits matching approval digest | Compromised/third-party UI cannot substitute target/scope or intercept approval; high-impact approval denied without trusted confirmation | UI security integration | Critical |

## 3. Architecture conformance checks

The following checks should run in CI once interfaces exist:

- Core target has no direct dependency on distro-specific, desktop, cloud-provider, model-provider, sensor, or network server libraries.
- Only identity implementation can create authenticated session contexts.
- Only governance/capability authority can create authorization receipts.
- Only executor adapter can perform registered external side effects.
- No model, connector, plugin, or workspace target links to privileged policy/secret-store mutators.
- Every cross-zone ingress path applies size/depth/time bounds and provenance tagging.
- Every privileged action path includes a receipt-validation and audit seam.
- All adapters pass the same semantic contract suite.
- Public APIs do not expose SQLite handles, provider SDK types, raw role strings, or generic shell execution.

These are architecture constraints; exact enforcement may use C++ module boundaries, link-time dependency checks, static analysis, build graph inspection, or process permissions. Select the least complex mechanism that reliably proves the rule.

## 4. Test fixtures and deterministic controls

- Injectable monotonic clock and trusted wall-clock provider for expiry/skew tests.
- Deterministic test identity provider that cannot be linked into production targets.
- In-memory or temporary isolated persistence for unit tests; real SQLite/process restart tests for durability.
- Fake external connector returning hostile, malformed, delayed, oversized, and replayed content.
- Fake model returning policy-injection strings, forged structured fields, and sensitive-data requests.
- Two or more independent principals and device identities for scope isolation.
- Fault injection for audit unavailability, disk-full, process termination, stale policy, revocation race, and uncertain external outcomes.
- Secret canaries to detect accidental log, prompt, or artifact leakage.

## 5. Acceptance and reporting

**Owner acceptance (2026-12-26):** The owner accepted this 46-case plan as the G2 contract-test specification and traceability baseline. This accepts the scope and intended verification semantics; it does not claim that any of the 46 cases has been implemented or passed.

A case is not passed because a corresponding test is planned. Each implemented case records command, environment, commit, test result, and relevant artifact. A critical negative test must prove no side effect occurred. Implementation and execution of the cases belong to later Leaps unless a specific test is required to validate a design artifact. Any dependent capability remains disabled until its applicable critical contract cases pass.
