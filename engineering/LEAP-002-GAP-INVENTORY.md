# LEAP-002.1 — Cognitive Substrate and Authority Gap Inventory

- **Status:** COMPLETE — inspected current Genesis-native API, implementation, tests, and G2 contracts
- **Baseline:** `1ca8ef0c6b465c95196d5a70ede2945cdb4f7ef63251296751b8da8b7466574c`
- **Host:** Dell5560 / Fedora 45
- **Scope:** `core/cognitive_substrate/`; no changes to implementation code in this inventory

## 1. Current native implementation

The only Genesis-native core target currently present is `sovereign_cognitive_substrate`, built from `core/cognitive_substrate/src/cognitive_store.cpp`. Its public header is `core/cognitive_substrate/include/sovereign/cognitive_store.hpp`. It links SQLite and OpenSSL Crypto; the code uses C++23 and has no model, GPU, cloud, or network dependency. The test executable is `cognitive_store_tests`; CTest exposes three entries: the unit suite and separate-process writer/reader continuity checks.

The public API currently exposes:

| API | Current behavior | Authority implication |
|---|---|---|
| `CognitiveStore::Open(path)` | Opens/initializes versioned SQLite store and validates integrity | Storage initialization only; no owner authentication |
| `identity()` | Returns persistent installation UUID, schema version, creation time | System identity is not a human principal or authenticated session |
| `state()` | Returns revisioned JSON state | No typed memory semantics or policy filtering |
| `events(limit)` | Returns bounded journal records | Read API has no principal, purpose, or access policy parameter |
| `verify_integrity()` | Validates SQLite structure, digests, event chain, and journal head | Local integrity evidence; no external trust anchor or authenticated origin |
| `append_event(EventInput)` | Appends caller-supplied event class/type/source/trust/provenance/payload | Evidence recording only; source and trust fields are caller-controlled |
| `update_state(expected_revision, json, timestamp)` | Optimistic revision update plus atomic state-transition event | State mutation is not governed by owner identity or policy |

The `AuthorizationRecord` event class is a journal classification. The public test proves that a record can be stored and read; it does not produce a grant, receipt, or permission. The API comment explicitly says it never grants authority. There is no executor or permission mutator, which is the correct fail-safe state and must remain true during this Leap.

## 2. Existing protections and limits

Implemented and host-tested in the current persistence slice:

- Stable random installation identity, versioned state, and append-only event history.
- Atomic state-plus-event updates and optimistic revision conflict rejection.
- JSON and input-size validation, bounded event paging, SQLite WAL/FULL durability, owner-only POSIX database permissions, and symlink refusal.
- Startup integrity checks, identity/state digests, event hash chain, journal-head/truncation detection, and fail-closed behavior for corruption or unsupported schema.
- Append-only triggers and a startup check that required triggers remain present.
- Separate-process restart continuity.
- A test explicitly demonstrating that `AuthorizationRecord` is evidence only.

Known limits documented by the existing implementation record:

- Event source IDs and trust labels are caller-supplied metadata, not authenticated principals.
- SHA-256 hash chaining is not a keyed trust root and cannot prevent a privileged attacker from rewriting the complete database and local chain.
- No authenticated session, principal proof, trusted approval channel, or production owner authenticator exists.
- No typed action/resource/purpose/scope request model exists.
- No consent service, policy engine, capability grant, authorization receipt, revocation registry, replay control, or execution-time revalidation exists.
- No action executor or external side-effect API exists.
- No audit pre-action/post-action correlation contract exists beyond generic append-only event storage.
- No protected policy store, trusted time service, cryptographic key custody lifecycle, or external audit checkpoint is implemented.
- Cognitive state remains a JSON document; semantic/episodic memory and retention/access semantics are open.

## 3. G2 contract-to-implementation gap

| G2 logical boundary | Required contract | Current Genesis implementation | LEAP-002 disposition |
|---|---|---|---|
| Identity provider | Verified principal proof, authentication strength, enrollment, revocation, bounded sessions | Installation UUID only; no human identity | Define opaque boundary; production authenticator deferred |
| Session context issuer | Non-publicly-constructible, expiring, revocable authenticated session | None | Define typed context and test-only issuer |
| Cognition | Inert thoughts/proposals; no authority minting | Event classes include Thought/Proposal; no executor | Preserve and test inert boundary |
| Governance/policy | Typed request evaluation; default deny; policy version and rationale | None | Implement bounded deterministic policy core |
| Consent/privacy | Purpose/resource/data-scope grant, expiry, revocation | None | Define and implement local consent semantics; no sensors |
| Capability authority | Exact-scope grant/receipt, expiry, revocation, policy/session binding | None | Implement in-process logical receipt ledger; not production cryptographic authority |
| Executor | Final validation and bounded side effect | None | Explicitly excluded; no executor added |
| Audit | Durable decision/intent/outcome correlation; fail closed when required | Generic append-only journal only | Define integration seam; do not claim action audit qualification |

## 4. Current test coverage boundary

The current CTest suite has three entries. The unit executable contains 13 named scenarios covering persistence/restart, invalid input, revision conflict, corruption/tampering, schema rejection, transaction rollback, bounded paging, UTF-8 paths, symlink refusal, append-only enforcement, and record-only authorization evidence. Two separate CTest processes validate cross-process persistence.

No current test executes G2 authority cases CT-001 through CT-009, CT-015, CT-019, CT-038, CT-045, or CT-046. In particular, the suite does not test owner authentication, consent, default-deny policy, exact approval binding, receipt expiry/replay, revocation races, trusted UI presentation, or an executor.

## 5. Implementation boundary for LEAP-002

LEAP-002 may introduce a separate `sovereign_governance` library and deterministic in-process tests. It may define test-only identity/approval fixtures and a logical receipt ledger. It MUST NOT expose a production API that treats caller-provided source labels, JSON fields, or model output as authenticated identity or owner approval. It MUST NOT add an executor or connect governance to live external operations.

Until production identity proof, trusted approval presentation, key custody/signing, trusted time, and durable revocation semantics are selected and implemented, the governance library is a local policy/authorization skeleton only. No capability produced by the skeleton is valid for consequential production execution.

## 6. Inventory conclusion

The persistence substrate is a useful, bounded foundation, but it is not an authority system. The next engineering step is a typed, model-independent policy/authorization core with default-deny semantics and test-only issuers. Authentication, cryptographic trust, owner-facing trusted approval, and execution remain separate future boundaries.
