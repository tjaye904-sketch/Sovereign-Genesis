# Primary Sovereign subsystem map

This map connects the recovered implementation baseline to the active Genesis requirements. Paths are relative to `implementation/upstream/`. The historical code is preserved as evidence and a starting point; it is not automatically the final design.

| Sovereign capability | Primary source files/directories | Genesis requirement(s) | Porting boundary / review |
|---|---|---|---|
| Sovereign identity and continuity | `core/identity/identity_service.*`, `identity_config.*`, `identity_store*`, `identity_types.hpp` | ID-001, GOV-001 | Separate Sovereign's persistent identity from host/user authentication. Protect identity roots and recovery. |
| Owner identity and verification | `core/identity/owner_verification.hpp`, `owner_face_*`, `owner_trusted_device_*` | GOV-001, AWR-001 | Biometrics are optional, local, consented and warn-only for state awareness; never infer intent or grant authority. Hardware acceptance is unproven. |
| Moral and operational governance | `core/governance/`, `core/policy/` | MOR-001, GOV-001, DEV-001 | Genesis constitutions govern. No runtime policy or self-modification may silently amend constitution or owner authority. |
| Curiosity and inquiry | `core/cognitive/curiosity_engine.*`, `initiative.*`, `planning_engine.*`, `reasoning_engine.*`, `reflection_engine.*` | CUR-001, INT-001, GEN-001 | Implement observe → question → prioritize → investigate → verify → integrate → reflect → propose. Persistent inquiry must be bounded by governance and resource budgets. |
| Cognitive orchestration and decisions | `core/cognitive/cognitive_service.*`, `orchestration_engine.*`, `decision_engine.*`, `intent_types.*`, `adversarial.*` | ID-001, INT-001, GOV-001 | Keep cognition distinct from action authority. Plans and proposals do not execute without capability authorization. |
| Memory and knowledge | `core/memory/`, `core/semantic/`, `core/archive/` | MEM-001, WLD-001 | Require provenance, source trust labels, retention/deletion semantics, encryption, export and recovery tests. |
| Model abstraction and inference | `core/model_router/` | ID-001, SUB-001 | Model providers are replaceable inference backends; no provider becomes Sovereign's identity or governance authority. |
| Capability inventory and authorization | `core/capability/`, `core/capability_inventory/`, `core/agent/` | GOV-001, AWR-001, DEV-001 | Default-deny, least privilege, explicit grants, expiry/revocation and auditable provenance. Inventory is observation, not permission. |
| Execution and tool invocation | `core/executor/`, `core/domain/`, `core/product/` | GOV-001, DEV-001 | Separate proposal/planning from execution; require scoped capabilities and owner approval for sensitive operations. |
| Audit and transparency | `core/audit/`, `core/diagnostics/`, `core/observability/` | GOV-001, REL-001 | Durable, tamper-evident, privacy-minimized records; never log raw sensor data or secrets by default. |
| Continuous runtime and scheduling | `core/agent/`, `core/goals/`, `core/briefing/`, `core/os_runtime/` | INT-001, CUR-001, ENG-001 | Must continue after prompts while honoring quiet hours, interruption budgets, resource ceilings and explicit stop/pause controls. |
| Presence and native interaction | `core/presence/`, `apps/presence/`, `apps/daemon/presence_chat_service.*` | UI-001, ENG-001, IDN-001 | Presence is the native interface, not a chat window bolted onto a desktop. Avatar adaptation requires preview, versioning, accessibility and rollback. |
| Voice and sensor integration | `apps/presence/`, daemon presence services, camera portal probe | AWR-001, ENG-001 | Opt-in capture, visible state, per-session authorization, local processing and immediate revocation. No passive recording. |
| Federation and device admission | `core/federation/`, `core/node/`, `core/adapter_registry/` | FED-001, SUB-001 | New nodes/devices begin quarantined; authenticate, attest, scope and admit only after owner-authorized checks. |
| Platform abstraction | `core/adapters/`, `core/platform/`, `core/workspace/`, `core/workspace_runtime/` | SUB-001, BOOT-001 | Keep the intelligence core substrate-neutral; Linux/systemd/provider implementations belong behind contracts. |
| Synchronization and recovery | `core/sync/`, `core/archive/`, `core/secrets/` | MEM-001, FED-001, REL-001 | Verify integrity, provenance, encryption, transactional import and rollback; never trust imported peer data or archives by default. |
| Experimental event runtime | `core/runtime/` | INTG-001, REL-001 | Historical build option was OFF and this tree contains quarantined trace-bloat artifacts. Do not enable or promote until independently reviewed. |
| User-facing applications | `apps/cli/`, `apps/daemon/`, `apps/presence/`, `apps/companion/` | BOOT-001, UI-001, INTG-001 | Re-evaluate as surfaces of one coherent native experience, not independent identities or authority domains. |

## Genesis-native implementation already established

| Native capability | New implementation | Requirements | Boundary / remaining work |
|---|---|---|---|
| Persistent system identity | `core/cognitive_substrate/` | ID-001, MODEL-001 | UUID and identity schema persist independently of model and host login; authenticated owner identity and richer self-model are separate future layers. |
| Versioned cognitive state | `core/cognitive_substrate/` | MEM-001, DEV-002 | JSON document, schema version, revision, integrity digest, and state/history atomicity; typed memory classes, retention, export, deletion and migration remain open. |
| Provenance-bearing event history | `core/cognitive_substrate/` | EPI-001, ACT-001, REL-001 | Append-only classes, source/trust labels, timestamps, provenance JSON and SHA-256 chain; caller labels are not authenticated, and local hashes are not a remote trust anchor. |
| Thought/proposal/authorization/action separation | `EventClass` record taxonomy | ACT-001, GOV-001 | Authorization records are inert evidence only; no permission grantor, executor, or external action path exists in this slice. |

## First implementation extraction order

1. **Constitutional enforcement:** governance, policy, identity boundaries, capability authorization and audit.
2. **Cognitive foundation:** memory/provenance, reasoning, curiosity, planning, reflection, initiative and orchestration.
3. **Persistent operation:** scheduler/runtime, awareness, model abstraction and resource governance.
4. **Native experience:** Presence, voice, avatar lifecycle and interaction continuity.
5. **Platform and federation:** substrate adapters, workspace runtime, node trust, quarantine and boot integration.

Each extraction is a separate bounded change: map dependencies, define platform-neutral interfaces, port one slice, add focused tests, verify negative authorization cases, update docs, then commit. Do not bulk-enable experimental or host-specific code.

## Known qualification limits

The historical L147 suite results are historical evidence only. They do not qualify the new Genesis architecture, Fedora host integration, real camera/microphone capture, biometric owner verification, general intelligence, or cross-platform operation. These require fresh, requirement-linked verification.
