# Sovereign implementation source import

- Imported from: owner-maintained GitHub clone at `~/Projects/sovereign-archives/sovereign-os-github/sovereign-os`
- Source repository: `https://github.com/tjaye904-sketch/sovereign-os.git`
- Exact source commit: `52e9efeb5063db34a37181d4276834d6f53908d1`
- Import date: 2026-12-25
- Source branch: `main`

## Imported implementation

The `upstream/` directory preserves the source layout for the primary implementation and its tests:

- `core/`: governance, identity, policy, cognitive services (including curiosity, reasoning, planning, reflection, initiative and orchestration), memory, model routing, capability control, audit, secrets, federation, presence, workspace, runtime and platform adapters.
- `apps/`: daemon, CLI, Presence UI, camera portal probe and Android companion.
- `integrations/`: computer-use and hub capability integrations.
- `testing/`: subsystem tests and test support.
- Top-level `CMakeLists.txt` and `LICENSE` are retained as source build/provenance context.

The `upstream-reference/docs/` directory contains selected historical architecture and service specifications. These are reference material, not replacements for the active Genesis constitutions and requirements.

## Import policy and limitations

1. This is a source-preserving baseline import, not a merge, rewrite, or declaration that every historical implementation is production-ready.
2. The source clone and its Git history remain untouched. The imported files are a working copy; the exact source commit above is the provenance anchor.
3. OS-specific implementations remain adapters. New core contracts must not depend on Fedora, NixOS, systemd, or a particular desktop environment.
4. `core/runtime/` is retained for traceability but was explicitly opt-in and quarantined in the source build; it is not enabled by this import.
5. Owner biometric verification, face-template storage, sensor capture, camera/microphone access, and trusted-device admission remain permission-gated. Historical tests do not constitute real-hardware or production authorization.
6. No credentials, service-state archives, LUKS images, host configuration, Nix deployment, ISO payloads, generated build products, or vendor evidence were imported.
7. Before any module is promoted into the new native architecture, map it to Genesis requirements, inspect its dependencies and trust boundaries, run focused tests, and adapt it behind platform-independent contracts where required.
8. No remote was added, no push was performed, and the source clone was not modified.

## Initial subsystem map

| Sovereign responsibility | Historical source location | Initial disposition |
|---|---|---|
| Identity and owner verification | `core/identity/` | Preserve; security review and provider boundary required |
| Governance and authority | `core/governance/`, `core/policy/` | Preserve; reconcile against active constitutions |
| Curiosity and inquiry | `core/cognitive/curiosity_engine.*`, initiative/planning/reasoning/reflection/orchestration | Preserve; map to continuous inquiry lifecycle |
| Memory and provenance | `core/memory/`, `core/archive/`, `core/sync/` | Preserve; assess persistence, deletion, encryption and provenance |
| Capabilities and execution | `core/capability/`, `core/executor/`, `core/agent/` | Preserve; enforce least authority and owner approval |
| Awareness and observability | `core/observability/`, `core/capability_inventory/`, `core/platform/` | Preserve; separate observation from intent/authorization |
| Federation and quarantine | `core/federation/`, `core/node/`, `core/adapter_registry/` | Preserve; retain zero-trust admission model |
| Presence and interaction | `core/presence/`, `apps/presence/`, daemon presence services | Preserve; UI/runtime integration review required |
| Platform integration | `core/adapters/`, `core/platform/`, `core/os_runtime/`, integrations | Adapter layer; do not make it part of intelligence identity |
| Experimental event runtime | `core/runtime/` | Quarantined; source had build option OFF |

## Verification

The import verification record reports file-by-file SHA-256 comparison against the pinned source tree. No code has yet been promoted into the new architecture's build graph.
