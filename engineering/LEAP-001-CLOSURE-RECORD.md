# LEAP-001 Closure Evidence — G2 Architecture Contracts & Threat Model

- **State:** G2 design acceptance complete; Git integration and post-merge verification pending.
- **Date:** 2026-12-26
- **Host:** Dell5560 / Fedora Linux 45
- **Branch:** `leap/001-architecture-contracts-threat-model`
- **Owner acceptance:** The owner approved D1=B, D2=B, D3=B, D4=D; waived independent security review as a G2 prerequisite; and directed completion of G2 closure. The 46-case contract plan is accepted as a design/verification specification.

## 1. Accepted design baseline

The G2 design baseline contains 18 logical component contracts, 9 trust zones, 8 data flows, 14 protected assets, 12 actor classes, 26 threat scenarios, and 46 proposed contract cases. All 18 component contracts include the nine catalog fields: logical owner, purpose/state, inputs, outputs, dependencies, trust/authority, failure, resource bounds, and linked tests. All 46 contract cases map to at least one component; all threat references resolve to the 26 defined threat IDs.

The architecture alternatives and trade-offs are documented. The owner-approved decisions are D1=B (portable offline recovery root plus device-bound credentials), D2=B (passkey/FIDO2 primary, offline recovery, risk-based step-up), D3=B (hardware-backed keys where available, protected software fallback), and D4=D (hardware monotonic plus owner-held offline signed checkpoints).

## 2. Owner waiver and residual process risk

Independent security review was not performed. The owner explicitly waived it as a G2 acceptance and LEAP-001 closure prerequisite on 2026-12-26. This is an accepted process risk and is not evidence of independent review, penetration testing, certification, or production security. The waiver applies to this G2 gate only; it does not remove independent-review requirements for future protected constitutional/policy changes or any later Leap charter that explicitly requires such review.

## 3. Deferred design details

The owner-approved D1–D4 directions do not select every implementation protocol. Before dependent capabilities are enabled, bounded ADRs and focused tests must specify recovery ceremony and lifecycle; authenticator compatibility and trusted confirmation; receipt algorithm/key custody/rotation/replay/revocation/time semantics; audit checkpoint format and loss/recovery; database encryption and retention; IPC isolation and authentication; Device Fabric enrollment/offline revocation; and platform boot-integrity fallbacks. An affected capability remains disabled or non-authoritative until its required details are specified and verified.

## 4. Contract-test plan acceptance

The owner accepted `engineering/G2-CONTRACT-TEST-PLAN.md` as the 46-case G2 verification specification. These cases are not represented as implemented or passed. Their implementation and execution are assigned to later Leaps; a dependent capability cannot be enabled until its applicable critical contract tests pass.

## 5. Fresh host verification

Clean out-of-tree Release verification on Dell5560 / Fedora 45:

```sh
cmake -S . -B /tmp/sovereign-genesis-g2-closure-clean-20261226 -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/sovereign-genesis-g2-closure-clean-20261226 --parallel 10
ctest --test-dir /tmp/sovereign-genesis-g2-closure-clean-20261226 --output-on-failure
```

- Configure: PASS (GCC 16.2.1, OpenSSL 4.0.4, SQLite 3.54.1).
- Clean Release build: PASS, 8/8 build steps.
- CTest: PASS, 3/3 (`cognitive_store_tests`, `cognitive_store_process_writer`, `cognitive_store_process_reader`).
- `git diff --check`: PASS.
- Documentation/traceability audit: PASS, 11 files; 329 Markdown table rows; 18 components with 9 required fields each; 26 threat IDs; 46 unique contract cases; 46/46 cases mapped; no unknown threat references; zero placeholder/whitespace/table-shape errors.

The 3/3 CTest suite verifies only the existing cognitive persistence slice. It does not execute the 46 G2 contract cases or qualify identity, authorization, cryptographic custody, GUI/Presence, Device Fabric, boot, cross-substrate behavior, or the whole security model.

## 6. Integration evidence

To be completed after the closure commit is pushed and merged: record closure commit, PR/merge commit, verified `main` HEAD, remote synchronization, post-merge clean build/CTest, and branch/worktree cleanup. LEAP-001 must not be marked fully CLOSED until this section is complete.
