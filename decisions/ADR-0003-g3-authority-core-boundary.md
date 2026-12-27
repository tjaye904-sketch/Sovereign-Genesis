# ADR-0003 — G3 Authority Core Boundary

- **Status:** ACCEPTED for LEAP-002 scope
- **Date:** 2026-12-26
- **Decision owner:** Sovereign project owner (delegated engineering implementation within the accepted charter)

## Context

The current Genesis-native `CognitiveStore` persists state and events but does not authenticate principals, enforce consent, evaluate policy, issue authorization receipts, or execute actions. G2 defines these as distinct logical responsibilities. The Dell target favors a CPU-first modular core with minimal runtime dependencies.

## Decision

Implement the first authority/governance capability as a separate, platform-neutral C++ library with explicit typed contracts and deterministic tests. Keep it in-process initially to minimize resource and deployment overhead, while preserving interfaces that can later be placed behind an OS-enforced process boundary. The library may evaluate and record authorization state but will not expose an executor or any external side-effect API.

Test-only issuers may construct opaque session and approval evidence for deterministic tests. They must be isolated from production targets. No production owner authenticator or production receipt signing protocol is selected by this ADR.

## Alternatives considered

| Alternative | Benefits | Costs / risks | Decision |
|---|---|---|---|
| Put authority logic inside `CognitiveStore` | Minimal new target | Conflates persistence and authority; violates component ownership; increases confused-deputy risk | Reject |
| One process/service per authority component immediately | Stronger isolation potential | Requires IPC authentication, service lifecycle, policy store, and resource overhead before interfaces stabilize | Defer |
| Separate in-process governance library with narrow API | Low overhead, testable, clear separation, future process boundary | C++ type boundaries are not an OS security boundary | Adopt for this bounded slice; explicitly not production isolation |
| Reuse historical upstream governance directly | Faster apparent coverage | Historical components have caller-asserted authority weaknesses and dependencies not accepted by Genesis | Reject for this Leap |

## Consequences

- `CognitiveStore` remains a persistence primitive and is not modified to grant authority.
- The first implementation is a CPU-only library with no model, GPU, network, or distro-specific dependencies.
- Test fixtures are not production identity or trusted approval.
- The process-local ledger is not durable and cannot be used for consequential execution.
- Future isolation must use OS-enforced boundaries, authenticated IPC, and narrow capability release; an in-process module boundary alone is not a security boundary.
