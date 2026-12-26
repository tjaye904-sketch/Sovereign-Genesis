# G2 Owner Decisions — Identity, Trust Anchors, and Recovery

- **Status:** D1–D4 OWNER-APPROVED on 2026-12-26 — independent review waived as a G2 prerequisite by owner; remaining G2 acceptance criteria apply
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

**Owner decision (2026-12-26): APPROVED — B.** Keep an owner-controlled offline recovery root; issue distinct per-device credentials; use TPM/secure hardware as an additional device-bound protection where available, never as the only recovery path. No universal shared device password or key. Recovery ceremony, backup format, revocation, and recovery testing remain design/implementation work requiring explicit contracts and verification.

## D2 — Primary authentication and step-up

**Question:** Which proof should establish the owner session, and what should be required for sensitive operations?

| Option | Description | Benefits | Costs / risks |
|---|---|---|---|
| A — Password-only | Local password establishes owner session | Low hardware dependency | Phishing, reuse, keylogging and weak assurance; weak for high-impact approvals |
| B — Passkey/security key primary | Platform passkey or FIDO2 security key establishes session; offline recovery credential retained | Phishing-resistant option and no mandatory cloud identity | Hardware/platform compatibility and recovery UX must be designed |
| C — Multi-factor every session | Require multiple independent factors for all sessions | Higher assurance | Friction and accessibility burden; does not by itself prove action intent |

**Owner decision (2026-12-26): APPROVED — B.** Use a platform passkey or FIDO2 security key as the primary owner-session proof, with an offline recovery credential. Apply risk-based step-up for high-impact operations. Biometrics may be an optional local convenience factor only; they never establish request intent or action consent. Sensitive action approval remains a separate exact-action confirmation after authentication. Platform compatibility, fallback assurance, and trusted confirmation UX remain design and verification requirements.

## D3 — Cryptographic key custody and authorization receipts

**Question:** Where should signing/verification keys for sessions, grants, and authorization receipts live?

| Option | Description | Benefits | Costs / risks |
|---|---|---|---|
| A — OS-protected software key | Key stored through OS secret/keyring facilities with strict permissions | Works on broad substrates | Same-host privileged compromise may expose or replace key material |
| B — Hardware-backed key where available, protected software fallback | TPM/secure-element key on supported devices; explicit fallback with lower assurance | Better hardware isolation while retaining portability | Multiple assurance levels and recovery behavior must be explicit |
| C — External owner-held signing device | Sensitive receipts require an external security key/device | Strong separation from host | Added hardware dependency and interaction complexity |

**Owner decision (2026-12-26): APPROVED — B.** Use hardware-backed signing/verification keys where available, with an explicit lower-assurance protected software fallback. An external owner-held signing device (option C) is not adopted as the default; it may be proposed later for exceptionally sensitive operations, requiring separate owner approval. Authorization receipts must be unforgeable, short-lived, exact-scope, replay-resistant, and revalidated at execution. Algorithm suite, key derivation, storage, rotation, compromise recovery, and downgrade semantics remain unresolved technical design items that must be specified and tested before implementation; independent specialist review is advisory, not a G2 prerequisite under the owner waiver.

## D4 — Audit rollback detection

**Question:** How should Sovereign detect an attacker who can rewrite local state and the complete local hash chain?

| Option | Description | Benefits | Costs / risks |
|---|---|---|---|
| A — Local hash chain only | Keep current local append-only journal and integrity checks | Offline and simple; detects accidental/partial changes | Cannot prove history against a root-level attacker rewriting all local records |
| B — Hardware monotonic checkpoint | Periodically anchor a digest/counter in TPM/secure hardware | Stronger rollback detection without a cloud dependency | Not available on every substrate; TPM reset/replacement recovery needed |
| C — Owner-held external checkpoint | Periodically export a signed checkpoint to an owner-controlled offline device | Portable and independent of host filesystem | Requires owner-managed checkpoint cadence and custody |
| D — Hybrid B + C | Hardware checkpoint when available plus owner-held offline checkpoint for recovery | Stronger assurance and portability | More lifecycle and recovery complexity |

**Owner decision (2026-12-26): APPROVED — D.** Use a hybrid of hardware monotonic checkpoints where supported and owner-held offline signed checkpoints for portability/recovery. Define explicit reduced-assurance behavior when either anchor is unavailable. A local hash chain alone MUST NOT be described as tamper-proof. Checkpoint format, signing authority, cadence, rollback response, loss/replacement recovery, and offline operation remain design and verification requirements.

## D5 — Offline federation and revocation

**Question:** How long may an offline node rely on a previously issued grant when it cannot contact the owner's authority node?

**Engineering recommendation:** use short-lived, per-node leases with explicit expiry; no indefinite offline grants. On expiry or uncertain revocation state, deny new consequential operations and preserve only owner-approved local functions. The exact maximum lease duration should be set when Device Fabric is chartered, based on device role and risk.

## Current decision state

D1–D4 are owner-approved as recorded above on 2026-12-26. Approval establishes the selected design direction; it does not itself prove implementation correctness. On 2026-12-26, the owner explicitly waived independent security review as a G2 acceptance and LEAP-001 closure prerequisite. No independent review has been completed, and none is claimed. This waiver accepts the process risk of proceeding without an independent challenge; it does not waive the need to specify, implement, and test the recovery model, passkey/session lifecycle, key custody and assurance downgrade, authorization-receipt protocol, or hybrid audit checkpoint lifecycle. Cryptographic algorithm/protocol choices remain unselected and must be resolved through documented engineering decisions and verification before dependent implementation relies on them.

D5 is not an owner decision in this approval. Its proposed short-lived per-node lease and fail-closed expiry semantics remain a recommendation for the dedicated Device Fabric Leap, subject to its charter and owner review.
