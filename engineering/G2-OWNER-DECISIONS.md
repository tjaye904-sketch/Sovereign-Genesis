# G2 Owner Decisions — Identity, Trust Anchors, and Recovery

- **Status:** OPEN — owner direction required before the dependent identity/security implementation is authorized
- **Parent:** LEAP-001 — Architecture Contracts & Threat Model
- **Purpose:** Surface security and authority choices that must not be guessed by an implementation agent.

These decisions do not change the Sovereign mission or constitutional principles. They determine how those principles are enforced on real hardware and across owner-authorized devices.

## D1 — Owner root of trust and device recovery

**Question:** What should remain authoritative if a Dell device is lost, its TPM fails, or Sovereign is reinstalled on new hardware?

| Option | Description | Benefits | Costs / risks |
|---|---|---|---|
| A — Device-bound root | Each device's TPM/secure hardware is the primary root; recovery requires a device-specific recovery ceremony | Strong hardware binding and simple local operation | Hardware replacement can strand identity/data; portability and fleet recovery are harder |
| B — Portable owner root plus device-bound keys | Owner holds a portable offline recovery authenticator/key; each device receives distinct keys, sealed to TPM where available | Supports hardware replacement and multiple devices while retaining per-device isolation | Requires careful offline backup, loss/revocation, and recovery procedures |
| C — External account/cloud root | External identity provider or cloud account is the primary root | Familiar account recovery and cross-device enrollment | Creates a mandatory corporate/cloud dependency and conflicts with local independence |

**Engineering recommendation:** B. Keep an owner-controlled offline recovery root, derive/issue separate per-device credentials, and use TPM/secure hardware as an additional device-bound protection where available, never as the only recovery path. No universal shared device password or key.

## D2 — Primary authentication and step-up

**Question:** Which proof should establish the owner session, and what should be required for sensitive operations?

| Option | Description | Benefits | Costs / risks |
|---|---|---|---|
| A — Password-only | Local password establishes owner session | Low hardware dependency | Phishing, reuse, keylogging and weak assurance; weak for high-impact approvals |
| B — Passkey/security key primary | Platform passkey or FIDO2 security key establishes session; offline recovery credential retained | Phishing-resistant option and no mandatory cloud identity | Hardware/platform compatibility and recovery UX must be designed |
| C — Multi-factor every session | Require multiple independent factors for all sessions | Higher assurance | Friction and accessibility burden; does not by itself prove action intent |

**Engineering recommendation:** B for normal owner sign-in, with risk-based step-up for high-impact operations. Biometric signals may be an optional local convenience factor only; they never constitute request intent or action consent. Sensitive action approval remains a separate exact-action confirmation even after strong authentication.

## D3 — Cryptographic key custody and authorization receipts

**Question:** Where should signing/verification keys for sessions, grants, and authorization receipts live?

| Option | Description | Benefits | Costs / risks |
|---|---|---|---|
| A — OS-protected software key | Key stored through OS secret/keyring facilities with strict permissions | Works on broad substrates | Same-host privileged compromise may expose or replace key material |
| B — Hardware-backed key where available, protected software fallback | TPM/secure-element key on supported devices; explicit fallback with lower assurance | Better hardware isolation while retaining portability | Multiple assurance levels and recovery behavior must be explicit |
| C — External owner-held signing device | Sensitive receipts require an external security key/device | Strong separation from host | Added hardware dependency and interaction complexity |

**Engineering recommendation:** B, with C available for exceptionally sensitive operations if the owner wants it. Receipt semantics must be cryptographically unforgeable, short-lived, exact-scope, replay-resistant, and revalidated at execution. The algorithm suite and key rotation policy require a separate cryptographic review before implementation.

## D4 — Audit rollback detection

**Question:** How should Sovereign detect an attacker who can rewrite local state and the complete local hash chain?

| Option | Description | Benefits | Costs / risks |
|---|---|---|---|
| A — Local hash chain only | Keep current local append-only journal and integrity checks | Offline and simple; detects accidental/partial changes | Cannot prove history against a root-level attacker rewriting all local records |
| B — Hardware monotonic checkpoint | Periodically anchor a digest/counter in TPM/secure hardware | Stronger rollback detection without a cloud dependency | Not available on every substrate; TPM reset/replacement recovery needed |
| C — Owner-held external checkpoint | Periodically export a signed checkpoint to an owner-controlled offline device | Portable and independent of host filesystem | Requires owner-managed checkpoint cadence and custody |
| D — Hybrid B + C | Hardware checkpoint when available plus owner-held offline checkpoint for recovery | Stronger assurance and portability | More lifecycle and recovery complexity |

**Engineering recommendation:** D where supported, with explicit reduced-assurance mode when hardware or external checkpoint is unavailable. Never describe a local hash chain alone as tamper-proof.

## D5 — Offline federation and revocation

**Question:** How long may an offline node rely on a previously issued grant when it cannot contact the owner's authority node?

**Engineering recommendation:** use short-lived, per-node leases with explicit expiry; no indefinite offline grants. On expiry or uncertain revocation state, deny new consequential operations and preserve only owner-approved local functions. The exact maximum lease duration should be set when Device Fabric is chartered, based on device role and risk.

## Current decision state

No option is adopted by this document. Recommendations are design proposals, not owner approval. D1–D4 block final acceptance of the identity, authorization-receipt, and audit trust-anchor contracts. D5 may be finalized in the dedicated Device Fabric Leap if the G2 reviewer agrees that the expiry/fail-closed semantics are sufficiently specified here.
