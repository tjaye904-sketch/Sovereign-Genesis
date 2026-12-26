# G3 Authority & Governance Core — Implementation Record

- **Leap:** LEAP-002, G3 Authority & Governance Boundary
- **Slice:** 1 — CPU-first in-process policy and logical authorization ledger
- **Host:** Dell5560 / Fedora Linux 45
- **Compiler:** GCC 16.2.1 / C++23
- **Status:** IMPLEMENTED, COMMITTED, AND HOST-TESTED; not production-enabled
- **Implementation paths:** `core/governance/`, wired through `core/CMakeLists.txt`
- **Commit:** `629305038bad35431bff37ee506a008f26dd57e336b3f4138db33c434ffbfe27`
- **Verification tag:** `leap-002-slice1-verified-20261226`
- **Design:** `architecture/G3-AUTHORITY-GOVERNANCE-CONTRACTS.md`
- **Gap inventory:** `engineering/LEAP-002-GAP-INVENTORY.md`
- **ADRs:** ADR-0003 and ADR-0004

## 1. Implemented surface

A separate static library, `sovereign_governance`, now provides:

- Strongly typed principal, session, request, action, purpose, resource, policy, consent, approval, and receipt identifiers/values.
- Opaque `AuthenticatedSession`, `ConsentGrant`, and `OwnerApproval` values with non-public default constructors. A guarded test-only fixture constructs deterministic test evidence; its source is compiled only into `governance_tests`, not the production library.
- Explicit policy snapshots and rules with exact resource-ID allow-lists, exact allowed scope-value constraints, minimum owner-session authentication strength, consent/approval requirements, and bounded receipt lifetime.
- Default-deny evaluation with typed denial reasons for malformed requests, unknown actions, stale policy, invalid/expired/revoked sessions, insufficient authentication, invalid/expired/revoked consent, missing/mismatched/expired/revoked/replayed approval, invalid/expired/revoked/replayed receipt, request mismatch, and unavailable state.
- Exact request-value binding across principal/session, action, resource, purpose, scope, environment, target binding, and policy version. This is deterministic value equality, not a cryptographic digest.
- Process-local logical receipt issuance, request-ID idempotency, one-use consumption, policy-version invalidation, session/consent/approval/receipt revocation, and a mutex serialization point for consume/revoke races. The opaque receipt points to a private internal `CapabilityGrant` record; no grant object is exposed to cognition.
- Bounded policy and ledger inputs: up to 1,024 rules, 1,024 resource IDs per rule, 64 scope keys, 1,024 values per scope key, 64 scope entries per request, 10,000 ledger entries, and a maximum five-minute logical receipt lifetime.
- Fail-closed behavior when revocation-ledger capacity is exhausted.

The new library is separate from `sovereign_cognitive_substrate`. It does not modify `CognitiveStore`, link SQLite or OpenSSL, or add a model/GPU/network dependency. The production static archive contains only `governance.cpp.o`; test-fixture code is compiled into the test executable only. `governance_tests` links only the standard C/C++ runtime and thread support.

## 2. Test coverage

The governance test executable contains 15 named scenarios covering:

1. Private construction of session/consent/approval/receipt types.
2. Default-deny unknown action and stale policy.
3. Principal/session binding, expiry, revocation, and authentication strength.
4. Exact resource and scope allow-lists.
5. Required consent, purpose/resource/scope binding, expiry, and revocation.
6. Exact owner approval binding, expiry, and one-use issuance.
7. Owner-approval revocation before issuance and after receipt issuance.
8. Receipt target binding, expiry, revocation, one-use consumption, and replay rejection.
9. Request issuance idempotency and request-ID collision rejection.
10. Session revocation invalidating an outstanding receipt.
11. Policy replacement invalidating outstanding receipts.
12. Concurrent receipt consumption with exactly one winner.
13. Concurrent approval isolation across two distinct requests.
14. Serialized receipt revocation versus consumption race.
15. Duplicate/invalid policy configuration rejection and stable denial text.

### Verification evidence

| Check | Command / environment | Result |
|---|---|---|
| Clean Release build with warnings as errors | CMake/Ninja, `-DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS=-Werror`, parallel 10 | PASS, 18/18 build steps |
| Full CTest | `/tmp/sovereign-genesis-leap002-werror-20261226` | PASS, 4/4 |
| Repeated full CTest | `ctest --repeat until-fail:50 --parallel 4` | PASS, each of 4 CTest entries passed 50 repetitions |
| GCC static analyzer | Debug, `-fanalyzer -Werror`, parallel 10 | PASS, 18/18 build steps; CTest 4/4 |
| Source hygiene | `git diff --check` | PASS |
| Dependency inspection | `ar t` and `ldd` on governance target | PASS; production archive has only governance object; no SQLite/OpenSSL/model/network dependency in governance target |

The existing cognitive persistence tests also pass in every full CTest run, preserving the prior 3-entry suite. No independent review is required under the project owner decision.

## 3. Sanitizer limitation

AddressSanitizer and UndefinedBehaviorSanitizer builds were attempted, but the local GCC runtime installation is incomplete: the linker cannot locate `/usr/lib64/libasan.so.8.0.0` and `/usr/lib64/libubsan.so.1.0.0`. CMake therefore cannot complete even its compiler probe with those sanitizer flags. Sanitizer tests were **not run** and are not claimed as passed. This is an environment/toolchain limitation, not a source test result.

## 4. Explicit limitations — not production authorization

- The ledger is in-memory and process-local. It does not survive process restart and is not a durable revocation source.
- `AuthorizationReceipt` is a logical opaque handle with a predictable local sequence ID. It is not signed, encrypted, cryptographically unforgeable, or valid outside this process.
- Request binding uses exact C++ value equality, not a cryptographic digest or signature.
- Test-only fixtures simulate trusted session, consent, and owner-approval evidence. No production authenticator, passkey/FIDO2 integration, trusted UI, or owner proof exists.
- C++ private constructors and library separation are API-level boundaries, not OS-enforced process isolation. A future production trust boundary needs protected processes, authenticated IPC, and narrowly released capabilities.
- Policy snapshots are supplied in-process; there is no protected/versioned policy store or authenticated policy update path.
- No durable audit integration, external checkpoint, trusted clock service, cryptographic key custody, receipt signing, or recovery ceremony exists.
- There is no executor, shell/process launch, connector mutation, sensor, network operation, or other external side effect. No receipt from this library may authorize consequential production execution.
- G2 CT-019 is only partially addressed by request-issuance idempotency; executor-side side-effect idempotency remains deferred. CT-015 audit dependency, CT-009 presence/intent, CT-046 trusted approval presentation, and production identity/crypto cases remain open.
- Cross-platform builds beyond Dell5560/Fedora 45 remain unverified.

## 5. Acceptance interpretation

This slice proves a bounded, deterministic, default-deny governance core and its local concurrency semantics. It does not prove production identity, cryptographic trust, durable revocation, audit qualification, or safe external execution. All production authority-sensitive capabilities remain disabled until those boundaries are separately implemented and tested.
