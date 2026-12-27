# ADR-0006 — Process-Local Task Ledger and Idempotency Boundary

- **Status:** ACCEPTED FOR LEAP-004 DOMAIN SLICE
- **Date:** 2026-12-26
- **Decision owner:** Sovereign project owner

## Context

The existing `CognitiveStore` assigns a fresh UUID and sequence to each append. It has no idempotency key, canonical request digest, task index, or replay checkpoint. A hash-chained append-only journal does not by itself prevent duplicate task creation or duplicate external effects.

## Decision

LEAP-004 implements a process-local, side-effect-free task ledger. An idempotency key binds to a canonical request digest (lowercase 64-character SHA-256 hex). The domain layer validates the representation and compares exact digest values; canonical serialization and digest computation are future adapter responsibilities.

- Same key and same digest returns the existing task.
- Same key and different digest is rejected.
- A task ID cannot be rebound to a different key/digest.
- The key remains reserved while the in-memory ledger exists.
- No exactly-once external execution claim is made.
- No durable idempotency, multi-process lock, or restart recovery is implemented.
- The task ledger is not connected to `CognitiveStore` in this Leap.

## Consequences

This provides deterministic domain behavior and testable conflict semantics without implying durable deduplication. A later persistence adapter must atomically commit task creation, idempotency mapping, and event history, then test crash/restart/replay behavior before any executor can rely on it.
