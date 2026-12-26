# ADR-0001: Establish Sovereign Intelligence as the AI-Native Operating Environment

Status: Proposed Genesis baseline\
Date: 2026-12-24\
Decision owners: Project owner; architecture authority to be designated.

## Context
The intended destination is a bootable AI-native operating environment in which Sovereign Intelligence is the native intelligence and primary user interface. Conventional OSes are infrastructure substrates. Sovereign must remain continuously active, curious, capable of authorized world observation, proactive owner engagement, self-development, and adaptive visual identity while remaining grounded in protected moral principles and owner governance.

Historical implementations include useful work across NixOS, host integration, daemon/runtime, memory, Mission Control, voice, chat, identity verification, and deployment. These are source assets, not definitions of the final architecture.

## Decision
Create a distinct Sovereign Intelligence architecture and recovery/migration path. Preserve previous repositories and deployment artifacts. Define stable platform-independent core contracts and place Fedora first as a host adapter. Treat bootable presence, continuous intelligence, external observation, proactive engagement, moral constitution, adaptive avatar, and disciplined phase governance as foundational requirements.

## Consequences
Positive: explicit separation between intelligence identity and operating-system substrate; historical implementation can be reused selectively without inheriting old architectural assumptions; requirements, decisions, and tests can be traced to the founding vision.

Costs and risks: recovery, architectural mapping, and selective porting are required; some existing components may need refactoring or replacement; general intelligence remains an aspiration requiring measurable evaluation, not an assumed result.

## Guardrails
No destructive changes to original recovery sources. No blanket deletion of Linux, chat, voice, desktop, or assistant-related code; retain useful capabilities as adapters or channels when they serve the architecture. No unreviewed constitutional or governance changes.
