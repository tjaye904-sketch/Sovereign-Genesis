# ADR-0002: Use a Modular Core with Explicit Trust and Authority Ports

- **Status:** PROPOSED — LEAP-001 review required
- **Date:** 2026-12-26
- **Decision authority:** Project owner for foundational/security posture; architecture authority for implementation details within approved boundaries

## Context

Sovereign must remain CPU-first, model-independent, substrate-independent, locally useful, and governable. Its logical capabilities include cognition, identity, memory, governance, execution, audit, observation, Presence, Device Fabric, and substrate adapters. A process-per-component design would add significant operational and resource overhead on the initial Dell host, while a single unrestricted service would blur security boundaries and permit accidental authority bypass.

## Decision proposed

Adopt a modular core with explicit typed ports and adapters as the initial topology. Logical components remain independently testable modules. Process isolation is introduced only when a documented threat, privilege, fault-containment, or resource requirement justifies it. The semantic contracts remain identical across in-process and future IPC/network transports.

Cognition, identity, governance, consent, capability authorization, execution, and audit remain separate interfaces even when implemented in one process. The model and external connectors are untrusted adapters and receive no privileged authority constructors or ambient secret/network access.

## Alternatives

1. **Unrestricted monolith:** simplest wiring, but weakens authority separation and testability; rejected.
2. **Microservice per logical component:** strong potential isolation, but introduces IPC identity, deployment, failure, and resource complexity before demonstrated need; deferred.
3. **Modular core with explicit ports/adapters:** preserves semantic separation with low initial overhead and a migration path to process isolation; proposed.

## Consequences

- Every module boundary has a typed contract and failure semantics. Untrusted workers receive narrow data/capabilities over authenticated, bounded IPC and cannot construct trusted authority types.
- Build/link visibility and API ownership become security controls.
- In-process calls are not trusted merely because they share an address space; caller identity and authority must still be verified at the boundary.
- A future move to IPC must add authenticated transport, replay protection, and process-level least privilege without changing authorization semantics.
- This decision does not select a cryptographic receipt format, key store, owner root of trust, or final process isolation topology.

## Review questions

- Does the design adequately separate cognition from operational authority without over-fragmenting the CPU-first core?
- Which boundaries require process isolation immediately, and what evidence supports that requirement?
- Can the contract suite enforce that only designated modules create authenticated contexts and authorization receipts?
- Does the topology support desktop and headless server parity and later substrate replacement?
