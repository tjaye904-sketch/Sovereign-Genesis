# ADR-0004 — Defer Production Authorization-Receipt Cryptography

- **Status:** ACCEPTED DEFERRAL for LEAP-002
- **Date:** 2026-12-26
- **Decision owner:** Sovereign project owner (D1–D4 directions remain authoritative)

## Context

Owner decisions D1–D4 establish portable offline recovery, passkey/FIDO2 primary authentication, hardware-backed signing where available with protected software fallback, and hybrid hardware/offline audit checkpoints. They do not select a complete algorithm suite, canonical encoding, key derivation, key separation, signing format, trusted-time source, rotation/revocation protocol, downgrade behavior, or recovery ceremony.

## Decision

LEAP-002 will implement only logical, process-local authorization semantics for deterministic tests. It may compare exact canonical request representations and enforce expiry/revocation/one-use state within its in-process ledger. It MUST NOT claim cryptographic unforgeability, hardware-backed assurance, durable revocation, or production owner identity. No production action executor may consume these logical receipts.

Production receipt cryptography and key lifecycle are deferred to a bounded future ADR and implementation Leap after the required compatibility, custody, recovery, trusted-time, and failure requirements are fully specified.

## Consequences

- No cryptographic signing or key provisioning dependency is added in LEAP-002.
- The test ledger is not persisted and is not an authorization service for live operations.
- Production authority-sensitive capabilities remain disabled.
- Later implementation must bind exact request, principal/session, action, resource, purpose, scope, environment, policy version, nonce, expiry, revocation, and one-use semantics to cryptographically verified evidence.
