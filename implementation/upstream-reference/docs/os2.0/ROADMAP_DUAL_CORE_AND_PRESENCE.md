# Sovereign — Local Core, Unified Capability, and Desktop Presence Build Path

**Status:** Owner-directed local-first implementation path — 2026-12-20
**Active packet:** L147 — `leap/L147-branch-reconciliation`
**Integration parents:** L144 `2c487949924e9e9d5f8460718fb7eef51190ba98` and L146 `ab5e85089636e28781ebccce95cbff2f5067ca00`, common base `87661eecad90ec2442d77ecc304d911e4a6d11a5`
**L143 disposition:** Preserved as the parent packet; its camera portal probe is a one-frame transport foundation only. Owner identity verification and live camera operation remain unqualified.
**L142 disposition:** Paused by Owner-approved reordering. L142 is not marked passed, merged, tagged, or released. Its historical qualification work is preserved and may be resumed if it remains useful.

## Milestone namespace clarification

The branch leap/L147-branch-reconciliation is an administrative integration and preservation branch created to reconcile the L144 and L146 histories. Its L147 label is a branch-packet identifier, not the product roadmap's L147 milestone. Product roadmap L147 remains Owner-controlled local continuity; L148 and L149 remain the subsequent sync and operational acceptance stages. Keep these namespaces distinct in branch names, manifests, handoffs, and release evidence.

## Product target

Sovereign is one persistent AI-native operating environment. It has one identity, one governance lineage, one memory model, and one unified capability environment. It does not require permanent specialized OS/workspace nodes.

The Dell 5560 is the current primary local Core, development, build, and migration host. Sovereign's intelligence, memory, reasoning, governance, and workspace orchestration remain local and host-independent; NixOS is the initial host substrate, not the architecture itself. Owner-controlled encrypted backups and approved local client replicas provide continuity; a dedicated local continuity computer is a separately staged future target and not a hosted-cloud dependency. Portable Android, Windows, iPhone, and iPad clients may synchronize approved memory in bounded layers; they do not become independent authority or require a cloud Core. No external cloud compute/storage is part of the active deployment plan.

A separate Presence Runtime renders Sovereign's animated avatar on the desktop. The preferred layout is the second monitor as the primary living space, with a movable smaller presence on the main display.

## Implementation sequence

### L143 — Architecture realignment and temporary Dell Core + Presence foundation

- Reconcile canonical documentation to ADR-051/052/053.
- Preserve existing L142 work and branch history; do not claim its unfinished gates passed.
- Inspect the active daemon, model router, Mission Control sidecar, local display session, and existing voice components.
- Resolve the current interaction boundary: the system daemon already owns the live Sovereign data root; direct user-session CLI startup reports `restore_transaction_busy_or_lock_unsafe`. Presence must route through the existing daemon and must never open a second SovereignHost against the same data root.
- Build the smallest Core-owned, ephemeral interaction path with no tool execution or memory writes in its first slice.
- Create a separate Godot 4 desktop-presence project with a replaceable procedural 3D avatar, state animation, transparent presentation, monitor selection, and click-through input regions.
- Package and test in an isolated rootless Podman environment. Do not install Godot or experimental packages into the live Dell profile during development.
- Qualify the application on the actual Plasma Wayland session before claiming transparency, z-order, or click-through support.
- Keep the Core and Presence Runtime independently startable/stoppable.

**L143 software subgate:** the isolated CMake Release build passed, CTest passed 131/131, and the Godot 4.7.2 project scan plus headless scene runtime passed. This is not the full L143 exit. The separate Python mesh suite has since passed 43/43. Actual Plasma Wayland overlay qualification, live daemon/sidecar deployment, and end-to-end Presence chat remain open. No production host configuration, credential, or protected data was changed.

## L143 implementation status — 2026-12-14

- **Implemented in source:** daemon-owned asynchronous PresenceChatService; loopback/same-origin Mission Control submit/poll routes; bounded transient conversation jobs; metadata-only audit; no tools, host operations, or persistent-memory writes.
- **Implemented in source:** separate Godot 4.7.2 desktop Presence project with procedural avatar, transparent/borderless configuration, second-monitor preference, click-through avatar region, responsive chat panel, F6 conversation, F8 display cycling, Ctrl +/- sizing, and right-drag movement request. No microphone, camera, biometric, or room-presence capture.
- **Architecture alignment:** legacy 16 workspace profiles are reusable logical capability templates; permanent compute-node federation is not required. Permanent federation mutation requests fail closed; optional remote adapters remain.
- **Verified:** isolated CMake Release build exit 0; full CTest 131/131; Sovereign Mesh Python suite 43/43; Godot project/editor scan and headless scene runtime passed. Official Godot 4.7.2-stable Linux x86_64 archive checksum verified against the GitHub release asset.
- **Evidence:** `docs/os2.0/evidence/L143-temporary-core-presence/`.
- **Live Dell:** existing daemon, Mission Control sidecar, and Ollama remain active; Mission Control health returned HTTP 200; selected local model is installed. The new chat route is not deployed.
- **Still open:** GUI overlay behavior on Plasma Wayland; end-to-end live chat; package/deployment qualification; production host update. The Nix Presence package expression is present in the flake but its full derivation build has not been completed.



### L144 — Native interaction, embodied behavior, and independent Owner verification

- Implement two independent Owner-verification methods: local face verification using an explicitly enrolled protected template, and trusted-device cryptographic challenge-response using authenticated pairing. Either method independently grants the same full Owner role; neither requires the other.
- Preserve explicit Owner approval for consequential operations after identity verification; identity is not intent or blanket consent.
- Add bounded conversational sessions and transient context buffers.
- Add Core-driven idle/listening/thinking/speaking/curiosity/offline state events.
- Add local TTS and push-to-talk STT only after package/model provenance, permissions, and user-facing microphone controls are verified.
- Add expression, gaze, gesture, and speech synchronization interfaces.
- Add user controls for placement, scale, interaction, hide/show, and disable.
- Preserve no-retention-by-default behavior.

### L145 — Unified capability and observability environment

- Consolidate existing workspace/tool inventories into one capability registry.
- Normalize CPU, memory, storage, model, adapter, tool, execution, health, latency, error, and audit metrics.
- Retain source provenance, scope, timestamp, confidence/quality, and retention class.
- Retain logical workspaces only as on-demand isolated execution contexts.
- Reuse existing adapter contracts, trust registry, dispatch-time authorization, independent verifier, and replay ledger.
- Freeze permanent federation provisioning as a required milestone; preserve optional remote adapters.

### L146 — Dell local Core build, qualification, and migration

- Close the remaining source implementation slices and commit the exact tree.
- Run the exact-tree Release build, CTest, Python mesh, and Presence tests on the Dell using 12 processor cores.
- Build the pinned Dell NixOS 26.11 toplevel and retain derivation/output hashes, full logs, closure manifests, and exit status.
- Re-run current-source actual-daemon VM tests and package-specific runtime checks.
- Complete current-pin SBOM/license/vulnerability review and verify the current-state encrypted rollback backup.
- Complete the Dell hardware preflight: EFI/boot invariants, NVIDIA/display, audio/network, local model inference, daemon/Mission Control, Podman storage, encrypted Development volume, restart/reboot, and rollback.
- Activate only under a separately reviewed deployment packet and explicit Owner approval.

### L147 — Owner-controlled local continuity

- Preserve encrypted, independently restorable backups of source, host configuration, Sovereign persistent data, workspaces, and required credentials.
- Define local recovery targets and verify restore on an isolated local target before depending on them.
- Keep portable clients as governed replicas, not independent Core authorities.
- Keep offline startup and local reasoning available without external cloud services.

### L148 — Local synchronization, reconciliation, and recovery

- Implement authenticated, encrypted, versioned, idempotent synchronization for Owner-approved memory and configuration layers.
- Define one-writer epochs, fencing, rollback, and conflict quarantine for replicated state.
- Keep device onboarding quarantined until inspected and explicitly role-approved.
- Test device loss, account lockout, network partition, storage corruption, restore, and rejoin using local devices or isolated test environments.
- Do not enable automatic failover until a witness/quorum or equivalent fencing design prevents split brain.

### L149 — Operational acceptance and migration

- Verify one Sovereign identity and consistent governance across the Dell and approved client replicas.
- Restore the local Core and client state independently from protected backups.
- Demonstrate that offline local operation survives loss of external connectivity.
- Demonstrate no conflicting active-writer authority or unapproved memory replication.
- Complete the Dell migration without losing approved identity, memory, governance, audit, or inquiry continuity.
- Publish a verified operational handoff and recovery runbook.

### Later evolution

Curiosity-driven research, personality growth through approved experience, technological self-awareness, isolated self-development, self-designed embodiments, spatial/AR interfaces, holographic hardware, and robotics build on the stable dual-Core and governance foundations. These are not prerequisites for the initial desktop presence.

## Cross-cutting safeguards

- Owner authority remains final. Model output, sensor observations, and capability discovery never authorize action.
- No ambient microphone, camera, or biometric collection by default.
- No permanent compute-node federation requirement.
- No blind bidirectional sync or last-writer-wins reconciliation.
- No external cloud Core, cloud compute, or cloud storage dependency in the active deployment path; optional remote adapters never gain authority.
- No physical host rebuild/switch/reboot or protected service/data mutation as a substitute for isolated qualification.
- No commit, merge, tag, or publication until the exact packet and its evidence are reviewed and its required gates pass.

## Current Dell baseline (read-only, 2026-12-14)

- Host: `dell5560`; NixOS 26.11, kernel 6.18.67; 16 logical CPUs; 62 GiB RAM.
- KDE Plasma Wayland. One connected display observed: `eDP-1`, 3840×2400 physical, 1707×1067 logical at 2.25 scale. No second monitor was connected during inspection.
- Sovereign daemon, Mission Control sidecar, and Ollama are active.
- Mission Control health returned HTTP 200. Core doctor reported 6/6 checks passing, including hardened data root, intact audit chain, 27 seeded capabilities, inventory allowlist, purpose library, and policy engine.
- Owner-selected Ollama model `jaahas/qwen3.5-uncensored:4b` and embedding model `nomic-embed-text:latest` are installed. Ollama reported no model currently loaded.
- Godot is not installed in the host shell profile; the verified Godot 4.7.2 runtime is isolated in the L143 Podman build container. Whisper CLI and Piper remain absent; `pw-record` is present.
- Direct `sovereign-cli status/chat` from the desktop user failed with `restore_transaction_busy_or_lock_unsafe` while the system daemon was active. Do not bypass this by opening a second Core against the same data root. A daemon-owned interaction interface is required.
- The Mission Control API's `desktop-status` reports `headless` because the system daemon runs outside the interactive display session. The desktop adapter must detect monitors in the user session, not infer them from daemon service state.
- At baseline inspection no Podman containers were running. L143 subsequently created an isolated rootless build/test container; it is not a production service. Root filesystem had approximately 422 GiB available at baseline. Existing rootless images include the repository's L142 Nix build base and Debian/Nix images.

These observations describe the pre-build host baseline. The L143 software implementation and headless verification are recorded above; actual desktop-overlay behavior, live daemon chat integration, and temporary-Core deployment acceptance are still unqualified.
