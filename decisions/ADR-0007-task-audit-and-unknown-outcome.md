# ADR-0007 — Pre/Post Audit and Unknown-Outcome Semantics

- **Status:** ACCEPTED FOR LEAP-004 DOMAIN SLICE
- **Date:** 2026-12-26
- **Decision owner:** Sovereign project owner

## Context

G2 requires pre/post action audit consistency, audit dependency, and safe handling of interrupted side effects. The current event journal is durable and hash-chained, but the generic event classes do not correlate a task's intent, authorization evidence, outcome, and audit state. No executor exists.

## Decision

- Pre-action audit must be recorded before a task can enter `Ready` or `Running`.
- Pre-action audit failure blocks the task before the side-effect boundary.
- `Running` is only a logical marker in this Leap; it performs no operation.
- If a side effect may have begun and its result is not known, the task enters `OutcomeUnknown` and cannot be retried.
- If the result is known but post-action audit failed, the task enters `ReconciliationPending` and cannot be retried.
- Reconciliation must preserve task/correlation identity, record a reason and resolved outcome, and establish post-action audit completion before terminal closure.
- Cancellation/expiry after the side-effect boundary cannot promise that no effect occurred.

## Consequences

The domain model can test the required failure states, but it does not create durable audit evidence or production CT-015/CT-044 compliance. Those require a later atomic persistence adapter and executor boundary. No external side effect is enabled by this ADR.
