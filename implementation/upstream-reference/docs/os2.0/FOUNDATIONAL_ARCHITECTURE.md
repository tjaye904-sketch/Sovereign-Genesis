# Current Owner-directed architecture addendum — 2026-12-14

The intelligence-native architecture remains in force. The deployment and execution model is now governed by ADR-051, ADR-052, and ADR-053:
- No permanent workspace or compute-node federation is required. Capability domains are unified in one Sovereign registry; isolated workspaces are created on demand.
- The Dell 5560 is the current primary local Core. A dedicated always-on local computer is the planned independent continuity Core after acquisition and qualification.
- One Sovereign identity and one active-writer authority are maintained across Core placements. Replication is authenticated, encrypted, versioned, and conflict-aware. Automatic failover is not enabled until fencing or a witness prevents split brain.
- The animated desktop embodiment is a separate, portable Presence Runtime. It must use the existing Core's governed interface and cannot own or redefine identity.
- The current implementation sequence is ROADMAP_DUAL_CORE_AND_PRESENCE.md. Older deployment/federation language below is superseded wherever it requires permanent nodes or sixteen permanently provisioned workspace environments.

---

# Sovereign OS — Foundational Architecture Principle

- **Status:** Owner-directed architectural baseline
- **Introduced:** 2026-12-09
- **Decision record:** ADR-044-intelligence-native-operating-environment.md
- **Authority:** This document interprets and operationalizes the canonical build specification. It does not supersede constitutional authority, privacy, security, or maturity requirements.

## Foundational statement

Sovereign is an **AI-native operating environment** in which intelligence, reasoning, memory, governance, interaction, and adaptive orchestration form the primary operational layer between the user and computing infrastructure.

Underlying operating systems, kernels, desktop environments, applications, runtimes, and hardware interfaces are infrastructure and execution resources. They are accessed through explicit, replaceable adapters; they do not define Sovereign's identity or cognitive architecture.

Sovereign must continuously support discovery, evaluation, integration, and governed expansion of capabilities without being architecturally confined to one operating system, application ecosystem, or deployment topology.

The Dell 5560's existing NixOS installation is designated as the first host target when host integration resumes. Owner-directed sequencing (2026-12-10): host-specific integration is deliberately deferred until the host-independent intelligence core, Sovereign-native interaction, governed orchestration, and capability-control foundations meet their core acceptance gates. During this phase, do not perform Dell rebuilds, switches, provider enrollment/activation, workspace provisioning, or deployment qualification. Existing NixOS/platform work is preserved as an adapter implementation asset, not the active build objective.

## 1. Operating model

The intended control and execution path is:

    User
      |
      v
    Sovereign-native interaction and intent interface
      |
      v
    Sovereign intelligence
      reasoning | memory | curiosity | planning | awareness
      |
      v
    Identity | Governance | Policy | Capability Registry | Audit
      |
      v
    Operational orchestration and capability broker
      |
      +--> Host/platform adapters
      |      NixOS first; other supported Linux environments later
      |
      +--> Application adapters
      |      native APIs, IPC, accessibility/UI, bounded process interfaces
      |
      +--> Runtime/workspace providers
      |      local processes, containers, sandboxes, VMs, later remote nodes
      |
      +--> Hardware/service adapters
             storage, network, graphics, audio, input, sensors, accelerators
      |
      v
    Applications | files | data | networks | devices | compute | workspaces

This is a logical responsibility model, not a mandated process topology. Components may share a process or be split into services where reliability, security, or resource isolation requires it.

The intelligence layer interprets objectives and coordinates work. The operational layer translates authorized plans into typed capability requests. Adapters perform bounded interactions with concrete platforms and report evidence. No model output is itself an authorization.

## 2. Five governing principles

### IN-001 — Intelligence independence

The cognitive core, identity continuity, memory semantics, governance model, and capability contracts must not depend on a specific Linux distribution, kernel configuration, package manager, init system, or desktop environment.

- Platform-specific code belongs behind adapter contracts.
- The core consumes stable capabilities and evidence, not distribution-specific command assumptions.
- A host migration must not require changing Sovereign identity, memory meaning, governance rules, or workspace identity.
- Independence does not prohibit platform-specific implementations; it prohibits those implementations from becoming hidden core dependencies.

### IN-002 — Native operational authority

Sovereign must understand and coordinate computer operations through explicit native interfaces rather than being limited to launching applications or generating shell commands.

The operational layer should expose typed, discoverable, policy-checked capabilities for system state, files, processes, services, networking, storage, devices, application control, and runtime lifecycle as those capabilities are implemented and qualified.

- Each capability declares scope, inputs, outputs, risk, required permissions, prerequisites, and evidence.
- Direct host operations are mediated by the capability broker and applicable policy.
- Shell execution is one constrained adapter, not the universal control plane.
- Privileged or consequential operations require the applicable Owner decision and authorization.
- Observations are read-only by default; mutation is separately authorized.

### IN-003 — Universal application access through adapters

Sovereign should reach an application through the best supported interface available in its execution environment: a native API, IPC/RPC, command interface, accessibility interface, or controlled UI interaction.

“Universal” means the architecture has no arbitrary single-OS or single-application-framework ceiling. It does not promise every application is compatible, every interface is available, or every operation is safe or authorized.

- Application integrations are replaceable adapters with explicit capability contracts.
- The broker enforces identity, workspace scope, least privilege, approval, and audit.
- UI automation is a compatibility path, not a reason to bypass application or OS security.
- Unsupported interfaces produce an explicit unavailable/unsupported result; no synthetic success or unsafe fallback is permitted.

### IN-004 — Adaptive infrastructure

Sovereign must be able to evaluate and coordinate suitable infrastructure for a task: local process, sandbox, container, VM, accelerator, or approved remote compute.

- Initial deployment: one physical Dell host with the existing NixOS installation.
- Initial workspace isolation: local containers, sandboxes, or VMs according to workspace risk and requirements.
- KVM is an initial virtualization path; Proxmox compatibility is a future infrastructure option, not a cognitive-core dependency.
- Future federation may move workspace execution to dedicated nodes without changing Sovereign identity or granting nodes sovereign authority.
- Placement, migration, provisioning, and cutover require verified capability, trust, rollback, and Owner-approval gates.

### IN-005 — Governed capability expansion

Sovereign may discover missing capabilities, investigate implementations, compare alternatives, test proposals in isolation, and explain expected behavior, risks, dependencies, and evidence.

It may not grant itself new authority, unlock protected capabilities, silently modify core policy, deploy changes, or execute consequential operations. Capability discovery, implementation maturity, integration, permission, and Owner authorization are separate states.

## 3. Architectural boundaries

| Boundary | Owns | Must not own |
|---|---|---|
| Cognitive core | Reasoning, memory semantics, curiosity, planning, uncertainty, intent interpretation | Distribution-specific service control or implicit host privilege |
| Identity and governance | Principal/session identity, approval, policy, capability locks, revocation | Model-generated self-authorization |
| Operational control plane | Typed operations, resource discovery, scheduling, lifecycle coordination, evidence correlation | Independent authority to override Governance |
| Host/platform adapter | OS services, processes, filesystems, device and host lifecycle APIs | Sovereign identity or cognitive policy |
| Application adapter | Application APIs, IPC, accessibility/UI, bounded invocation | Broad host access unrelated to declared scope |
| Runtime/workspace provider | Process/container/VM lifecycle, isolation, resource limits, runtime receipts | Sovereign authority or cross-workspace data access by default |
| Hardware/service adapter | Device, accelerator, network, storage, audio and sensor access | Unmediated access to protected user data |

The repository's existing modules need not be renamed to match this table. The requirement is that dependency direction and authorization boundaries become explicit and testable.

## 4. Adapter contract requirements

Every platform, application, runtime, or hardware adapter must define:

1. Stable adapter identity, version, supported operations, and compatibility range.
2. Typed request and response schemas with bounded sizes and explicit error states.
3. Declared resource scopes and least-privilege operating identity.
4. Required capability IDs, governance decisions, and approval level.
5. Preconditions, timeout/cancellation behavior, idempotency where applicable, and failure semantics.
6. Evidence returned for observed state and completed operations; no success claims without verifiable results.
7. Audit correlation, data classification, retention, and secret-handling behavior.
8. Health, restart, revocation, upgrade, and rollback behavior appropriate to the adapter.
9. Conformance tests independent of a particular implementation.
10. Fail-closed behavior when the adapter is absent, stale, incompatible, or untrusted.

### L138 implementation status — provider-neutral adapter contract

L138 implements the shared contract family for host/platform, application, workspace/runtime, and hardware/service adapters in `core/adapters`. The contract carries stable identity/versioning, declared operations, typed domain payloads, principal-bound resource scopes, least-privilege permissions, capability/governance references, evidence provenance/digests/timestamps, health, Core-pinned descriptor trust, revocation/expiry, authorization-bound requests, and typed receipts/outcomes/errors.

Reusable validators enforce descriptor, invocation, receipt, provider-preflight, and conformance rules. The adapter contract library is OS-neutral; platform and workspace-runtime implementation libraries may depend on it, but the contract does not depend on a concrete OS or provider. See ADR-048 for the decision record and `evidence/L138-isolated-release/RESULTS.md` for exact branch-tree software verification (544/544 build steps, CTest 129/129, Python 43/43).

This is a verified contract layer, not a production adapter registry, trust service, routing/dispatch coordinator, or concrete provider implementation. No cross-OS operational guarantee or live Dell workflow is implied. Persistent Owner-governed trust enrollment, cryptographic provider attestation, concrete provider lifecycle, disposable NixOS VM qualification, and release qualification remain separate work.

## 5. Operational request lifecycle

A request to change or inspect the computer follows this logical sequence:

1. **Interpret:** Sovereign resolves the user's objective and identifies ambiguity or missing context.
2. **Discover:** the orchestrator identifies available adapters and capabilities without assuming they are authorized.
3. **Plan:** Sovereign forms a typed plan with dependencies, resource needs, expected effects, and uncertainty.
4. **Authorize:** Identity, Governance, Policy, capability locks, workspace scope, and Owner approval are evaluated outside model discretion.
5. **Execute:** the selected adapter performs only the approved bounded operation.
6. **Verify:** independent observations and adapter evidence establish what actually happened.
7. **Report:** Sovereign explains the result, deviations, remaining work, and confidence.
8. **Learn under governance:** durable memory or system changes occur only under their respective consent, retention, review, and approval rules.

Read-only observation may use a less restrictive authorization class where policy explicitly permits it. It is never a blanket entitlement to inspect every workspace or data source.

## 6. Deployment and portability model

| Stage | Deployment | Architectural requirement |
|---|---|---|
| First host after core acceptance | Existing Dell 5560, NixOS | Resume only after host-independent core, native interaction, governed orchestration, and capability-control acceptance gates pass; no host integration is active during the current phase |
| Single-host workspaces | Local process/container/sandbox/VM | Workspace isolation and resource contracts are provider-neutral |
| Alternate host support | Other Linux distributions and desktop environments | Implement and qualify host adapters without forking cognitive semantics |
| Virtualization expansion | KVM initially; Proxmox-compatible later | Hypervisor/provider interface remains replaceable |
| Federation expansion | Dedicated physical nodes as funding and approval permit | Authenticated node adapters provide scoped compute; authority remains in Sovereign Core |

The initial deployment must remain useful without physical federation. A future migration must preserve Sovereign identity, workspace identity, data provenance, policy, audit continuity, and recoverability.

## 7. Acceptance criteria

These criteria are **SPECIFIED** by this packet. They are not claims that the corresponding implementation already exists.

| ID | Acceptance criterion | Required evidence |
|---|---|---|
| IA-001 | Cognitive and governance components build and run without importing NixOS/Nix package or systemd-specific implementation details | Dependency audit, portable build/test target, negative dependency test |
| IA-002 | Host operations are accessed through a documented platform-adapter contract | Interface review and adapter conformance suite |
| IA-003 | No cognitive-core module invokes distribution-specific commands or APIs directly | Static/source dependency scan plus targeted tests |
| IA-004 | Capability discovery is separate from authorization and execution | Tests proving discovery cannot mutate, approve, or unlock |
| IA-005 | Native operations use typed requests, policy gates, Owner approval where required, and audit correlation | End-to-end positive and negative tests |
| IA-006 | Applications can be integrated through replaceable application adapters | At least two materially different adapter types and conformance tests |
| IA-007 | Runtime placement can select among supported local providers without changing cognitive semantics | Provider contract tests and real lifecycle qualification |
| IA-008 | A host/provider change preserves Sovereign and workspace identity | Migration/restore test with identity and provenance checks |
| IA-009 | Missing, untrusted, incompatible, or revoked adapters fail closed | Fault-injection, revocation, and unavailable-adapter tests |
| IA-010 | Capability expansion cannot bypass Owner authority | Governance, capability-lock, and audit regression tests |
| IA-011 | After core-first acceptance, the existing Dell/NixOS installation is the first supported host adapter; no host-specific work is required to complete the core-first phase | Later Nix evaluation/build and live-host regression, separately authorized and without an unapproved switch |
| IA-012 | Future federation adds compute without transferring authority | Node trust, scope, revocation, and cross-node authorization tests |
| IA-013 | Sovereign-native interaction accepts user objectives and produces explicit intent/plan objects without requiring the user to name an OS, shell, or application | Interaction contract tests with OS-neutral objectives and ambiguity/uncertainty handling |
| IA-014 | A governance decision is cryptographically bound to the exact immutable execution-sequence content it approves | Digest-binding tests; changed goal/step/requester or mismatched decision must fail before executor invocation |
| IA-015 | An executor cannot self-certify completion; a distinct verifier independently validates the exact evidence and expected postconditions; a durable ledger atomically claims the approved plan/decision and records verified steps before subsequent dispatch | Separate executor/verifier interface tests, evidence tamper/staleness/mismatch tests, durable claim concurrency, restart readback, partial-failure and terminal replay-rejection tests |
| IA-016 | Cognitive planning/orchestration can be built and tested without a concrete host adapter or platform-specific execution provider | Core-only build target, dependency audit, and deterministic injected-executor contract tests |
| IA-017 | User objectives are represented as typed OS-neutral intents with requester identity, objective, explicit constraints, scope, assumptions, and uncertainty; unresolved ambiguity remains explicit rather than inferred as permission | Intent validation, ambiguity/uncertainty, requester binding, and scope-preservation tests |
| IA-018 | Each planned operation is a typed requirement bound to a stable capability ID, operation, workspace/resource scope, dependency graph, risk, reversibility, and uncertainty; these fields are included in the governance-bound plan digest | Dependency DAG, scope tamper, risk/uncertainty digest, and governance mismatch tests |
| IA-019 | Capability discovery is descriptive and cannot grant permission, unlock a capability, approve governance, or execute; authorization, permission evaluation, and execution are separate fail-closed interfaces | Discovery side-effect tests, denied/locked/disabled/unavailable authorization tests, and proof that missing evaluators prevent executor invocation |

No criterion is VERIFIED merely because its interface, manifest, or unit test exists. Real host, application, runtime, isolation, recovery, and revocation boundaries must be exercised before operational claims.

## 8. Implementation sequence

1. Freeze this architecture as the governing target and reconcile the canonical specification, ADRs, repository overview, manifest, roadmap, and handoff.
2. Audit current source dependencies and map each existing subsystem to the boundaries above. Record actual dependencies and maturity; do not infer them from directory names.
3. Build the Sovereign-native intent and interaction contract so users express objectives rather than OS, shell, or application mechanics.
4. Build the host-independent orchestration and typed capability-control path: discovery, planning, decision binding, executor dispatch, independent verification, durable replay evidence, audit, and reporting.
5. Qualify the core lifecycle with deterministic injected providers and failure tests without requiring a live host adapter. No plan or model output may authorize itself.
6. Define application-adapter, platform-adapter, and runtime-provider conformance contracts; reuse existing provider-neutral workspace APIs where they fit.
7. After IA-001 through IA-016 core-first exit criteria are implemented and verified, resume host integration on the existing Dell/NixOS target under a separate deployment qualification packet.
8. Add alternate platform and virtualization adapters only when supported by conformance tests and a concrete deployment need.
9. Keep physical federation deferred until the first host and isolated workspace operation, recovery, and owner administration meet their acceptance gates.

## 9. Explicit non-goals and safeguards

- This architecture does not replace NixOS on the Dell or require a Sovereign-specific distribution. Dell/NixOS integration is a later phase and is intentionally paused during the current core-first build.
- It does not require a monolithic AI process, custom kernel, custom desktop shell, or immediate rewrite of existing C++ services.
- It does not promise compatibility with every application or device.
- It does not authorize unrestricted shell, root, network, filesystem, biometric, or cross-workspace access.
- It does not make Proxmox, Kubernetes, a cloud provider, or any particular hypervisor a core dependency.
- It does not make model confidence, inferred intent, trust scores, or successful tests substitutes for Owner approval.
- It does not change the existing operational completion gates or turn contract-only workspaces into operational environments.

**Governing rule:** Sovereign owns the intelligence, interaction, governance, and orchestration model. Operating systems and execution substrates are replaceable infrastructure, connected through explicit, testable, and governed adapters.

## Current implementation evidence — 2026-12-10

The accepted architecture remains the target; source-level compliance is still being earned. L134 typed intent/capability control is merged and passed isolated Release CTest 126/126 plus event-runtime Release CTest 143/143. L136 adds per-step dispatch-time authorization revalidation and passed exact-tree isolated software verification (524 build steps, CTest 126/126, Python mesh 43/43); NixOS VM and release qualification remain pending. The L135 static source audit confirms that sovereign_cognitive has no direct platform or OS-runtime CMake link, but the integrated product still contains host-bound provider defaults and POSIX/Linux seams in identity, workspace runtime, product bootstrap, replay storage, platform services, and daemon IPC. IA-001 is therefore **partially evidenced, not fully verified** for the integrated product. See docs/os2.0/ARCHITECTURE_DEPENDENCY_MAP_L135.md for exact target/source evidence and the follow-up adapter boundaries.
