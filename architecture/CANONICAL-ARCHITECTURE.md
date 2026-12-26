# Sovereign Canonical Architecture

## 1. System model
Sovereign Intelligence is the native intelligence and interaction layer of a bootable operating environment. Hardware, applications, files, networking, services, and workspaces form its operating domain. Linux distributions and future platforms are interchangeable infrastructure substrates.

## 2. Logical capabilities
1. Intelligence Core: reasoning orchestration, planning, context integration, uncertainty representation, and capability routing.
2. Memory Architecture: working, episodic, semantic, procedural, and project continuity with provenance, retention, and owner controls.
3. Curiosity Engine: question generation, gap detection, hypothesis formation, inquiry prioritization, and research continuity.
4. World Observation & Ingestion: authorized public information, connected services, and opt-in sensors; normalization, source verification, timestamps, provenance, and untrusted-input isolation.
5. Internal Awareness: health of Sovereign's own components, capabilities, resources, memory, tasks, and policy state.
6. Operating-Domain Awareness: governed understanding of applications, hardware, files, workspaces, services, and device state.
7. Moral Reasoning & Governance: protected principles, policy evaluation, authority checks, approvals, audit, and trust boundaries.
8. Proactive Engagement: relevance evaluation, timing, interruption management, channel selection, and owner feedback.
9. Identity & Adaptive Avatar: visual self-expression, continuity, versioning, preview, rollback, and accessibility.
10. Workspace & Orchestration: task execution, isolated experiments, scheduling, resource allocation, and federated compute coordination.
11. Bootable Interface: persistent, fluid presence; visual, voice, text, and direct interaction; application and domain integration.
12. Substrate Abstraction: stable contracts for boot, hardware, graphics, audio, networking, storage, security, service management, and virtualization.

These are logical boundaries. Do not create a separate process or microservice for every capability without measured need.

## 3. Continuous intelligence lifecycle
Observe → identify questions → prioritize → investigate → verify → integrate knowledge → reflect → propose improvements → preserve continuity → continue.

Prompt completion does not terminate this lifecycle. Resource governors, power states, owner quiet hours, network policy, and safety gates constrain how work proceeds. Idle must not mean intellectually dormant.

## 4. Boot and presence model
Target boot flow:
1. Firmware and substrate boot.
2. Secure platform and storage initialization.
3. Sovereign core and governance initialization.
4. Memory and authorized context recovery.
5. Hardware and operating-domain discovery under least privilege.
6. Interface and avatar presentation.
7. Continuous intelligence and curiosity scheduling.
8. Ready state with owner interaction available.

The target user experience is Sovereign itself, not a conventional desktop with a chatbot launched on top. Recovery, maintenance, and emergency access remain available as explicit system modes.

## 5. Substrate contract
Core capabilities must depend on documented interfaces, not distro-specific APIs. Platform adapters implement those interfaces and pass contract tests. Initial Fedora adapter; historical NixOS adapter evidence is recovered and assessed. Debian, Ubuntu, Proxmox/VM, and other substrates are future qualification targets.

## 6. Data and trust flow
All external inputs carry source identity, acquisition time, integrity metadata where available, trust classification, and retention decision. Content cannot modify system policy. Sensor data is purpose-limited and opt-in. Memory ingestion is governed and reviewable.

## 7. Cognitive architecture foundation

The detailed cognitive architecture contract is defined in `COGNITIVE-ARCHITECTURE-FOUNDATION.md`. It establishes model independence, epistemic discipline, causal and social cognition, self-correction, the separation of thought/proposal/action, consequence-aware action evaluation, developmental continuity, and CPU-first implementation constraints. This contract is normative for future cognitive-core design; it does not claim that these capabilities are already implemented.

## 8. Initial native cognitive substrate

The first implementation slice lives in `core/cognitive_substrate/`, outside the preserved historical import. It provides stable system identity, versioned JSON state, provenance-bearing event records, transactional state/history updates, and startup integrity checks. It is CPU-first and has no model, GPU, network, or OS-runtime dependency. Its event classifications do not implement authorization or execution. See `implementation/COGNITIVE-SUBSTRATE-RECORD.md` and `implementation/VERIFICATION-G3-SLICE-1.md`. This is a foundational persistence primitive, not a complete reasoning or memory architecture.

## 9. Integration and quality attributes
Security, privacy, accessibility, observability, resilience, portability, reproducibility, performance, resource fairness, and graceful degradation are cross-cutting requirements. Interfaces must be versioned and compatibility-tested.


## 10. Sovereign Presence & Experience Layer

Sovereign Presence is a first-class native system layer, not a third-party desktop widget or an optional chatbot window. Its purpose is to make Sovereign recognizably and reliably available throughout the owner's computing environment without becoming intrusive, surveillance-like, or controlling.

The layer includes:
- A polished, coherent native graphical experience for interactive desktop deployments.
- A persistent, recognizable visual identity and presence surface with clear availability and operating-state communication.
- Text and voice interaction, contextual interface elements, and accessible direct manipulation.
- Owner-controlled presentation, interruption policy, quiet hours, frequency limits, and decline/defer behavior.
- Explicitly permissioned microphone, camera, biometric, location, and other sensor use; presence must not silently enable sensors.
- Consistent interaction and identity across authorized desktop and mobile clients. A headless server retains the same intelligence and governance services and exposes an authenticated management interface rather than requiring a local GUI.
- Recovery, maintenance, and emergency access that remain available independently of the normal presence interface.

Presence means persistent availability and continuity, not constant interruption, continuous sensing, or a claim that every node must render an avatar.

## 11. Deployment profiles and owner identity

Sovereign is designed to become the primary operating environment on a machine, with its own first-run owner enrollment and sign-in. Dual-boot installation is an adoption and migration option, not the product's permanent architectural identity. The owner identity and authorization model belong to Sovereign and must not be delegated to an external desktop session or model provider.

Desktop and headless server are first-class deployment profiles of the same Sovereign platform:
- Desktop profile: bootable owner-facing environment, native GUI, persistent Presence, local applications, and direct hardware interaction.
- Server profile: headless operation, persistent intelligence services, memory, storage, coordination, and authenticated remote administration.
- Either profile must remain useful locally without requiring a remote server, cloud model, or network connection for essential local functions.

The deployment profile is a substrate/presentation choice; it does not create separate or competing Sovereign identities.

## 12. Sovereign Device Fabric

The Device Fabric is the platform-independent coordination and trust layer for devices and Sovereign nodes belonging to an owner's authorized environment. It provides discovery, cryptographic device identity, enrollment, quarantine, capability description, scoped grants, secure communication, revocation, lifecycle management, and auditable coordination.

New devices, peripherals, storage, operating-system images, and peer nodes enter a quarantine/Virtual Trust Bridge state before receiving access. Discovery does not imply trust; connectivity does not imply authorization; a capability advertisement does not grant permission. Each node receives distinct credentials and least-privilege capabilities under owner-controlled identity and policy.

The Fabric supports optional federation across desktop, server, laptop, mobile, and approved peripheral/IoT nodes. Nodes remain independently operable when disconnected. Synchronization and workload delegation are explicit, authenticated, policy-controlled, and revocable. A server is a peer infrastructure node, not the owner of Sovereign or a mandatory central brain.


## 13. G2 contract elaboration

The detailed component, authority, data-flow, interface, boot/session, and resource contracts are being elaborated in `architecture/G2-ARCHITECTURE-CONTRACTS.md` and `architecture/G2-COMPONENT-CATALOG.md`; the corresponding threat model is `security/G2-THREAT-MODEL.md`, owner decisions are in `engineering/G2-OWNER-DECISIONS.md`, and proposed acceptance cases are in `engineering/G2-CONTRACT-TEST-PLAN.md`. These G2 artifacts form the owner-accepted design baseline under LEAP-001 as of 2026-12-26. The owner established project-owned tests and documented self-review as the acceptance standard for all project gates; independent review is not required. The documents do not imply that the described controls are implemented.
