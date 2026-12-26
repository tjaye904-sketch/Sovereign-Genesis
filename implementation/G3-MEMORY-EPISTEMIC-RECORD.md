# G3 Memory & Epistemic Domain — Implementation Record

- **Leap:** LEAP-003, G3 Memory Semantics & Epistemic Provenance
- **Slice:** 1 — typed in-memory memory/claim model and epistemic validation
- **Host:** Dell5560 / Fedora Linux 45
- **Compiler:** GCC 16.2.1 / C++23
- **Status:** IMPLEMENTED, COMMITTED, AND HOST-TESTED; not persistent or production memory
- **Commit:** `40c2445154641db9e532c6739fcb35f53ab97c587ad6dad38362f4540162791b`
- **Verification tag:** `leap-003-slice1-verified-20261226`
- **Local recovery bundle:** `../sovereign-genesis-leap003-slice1-20261226.bundle`
- **Bundle SHA-256:** `08f359ab9e144cb31e09af0439da8a2c27bd307cf22193688583d7d6b7937974`
- **Implementation paths:** `core/memory/`, wired through `core/CMakeLists.txt`
- **Design:** `architecture/G3-MEMORY-EPISTEMIC-CONTRACTS.md`
- **Inventory:** `engineering/LEAP-003-GAP-INVENTORY.md`
- **Retention decision:** ADR-0005

## 1. Implemented surface

The new `sovereign_memory` static library provides a pure C++23 domain model with no database, model, GPU, network, or cloud dependency.

- Typed memory, claim, and evidence identifiers.
- Memory kinds: working, episodic, semantic, procedural, and project.
- Explicit provenance origin, source reference, capture/observation time, source-trust metadata, method, and transformation lineage.
- Evidence references plus an opaque `EvidenceVerification` value. Ordinary callers cannot construct a verification token; only a guarded test fixture exists in this slice. The token binds the complete evidence reference, validation method, and verification time.
- Epistemic states: unknown, assumption, inference, evidence-backed belief, verified knowledge, disputed, and retracted.
- Verified knowledge requires a matching validation token for non-model evidence. Model-generated evidence cannot self-validate.
- Optional confidence in 0–10,000 basis points, with explicit uncalibrated/empirical basis metadata. Confidence never promotes epistemic status.
- Temporal validity, sensitivity classification, and retention directive metadata.
- `MemoryGraph` with bounded records/relations/transitions, explicit claim revision lineage, derived-from links, support/refutation/contradiction relations, and reasoned epistemic transitions.
- Corrections create new versions; prior versions remain addressable. Retraction is an explicit terminal transition with a reason. Contradictory claims coexist; no automatic winner selection.
- No persistence adapter, no deletion API, no ingestion, and no real personal data.

## 2. Resource and behavior bounds

- Memory identifier and claim identifier: 128 bytes maximum.
- Content: 65,536 bytes maximum.
- Evidence references and derivation parents: 64 maximum per record.
- Provenance transformations: 64 maximum.
- Confidence: 0–10,000 basis points.
- Memory graph: 10,000 records, 50,000 relations, 100,000 transitions maximum.
- Epistemic transitions require explicit reason and cannot predate the record observation; verified transitions cannot predate evidence validation.
- Revision sequence must be contiguous and linked to the immediately preceding revision.
- Derived claims require existing parent claims and explicit derivation provenance/rationale.
- Contradiction/refutation relations require distinct claims; disputed status requires such a relation.
- Retracted revisions are terminal; reinstatement requires a new revision.

## 3. Test coverage

The memory test executable contains 16 named scenarios covering:

1. Explicit types and opaque evidence-verification construction.
2. Valid unknown memory record and graph insertion.
3. Invalid identifiers, content, provenance, and source-trust metadata.
4. Model-generated evidence cannot become verified knowledge.
5. Verified knowledge requires a token bound to exact non-model evidence.
6. Evidence-backed belief requires evidence and rationale.
7. Confidence range/calibration metadata and no status promotion.
8. Temporal validity and stale boundaries.
9. Ephemeral/session/owner-controlled retention requirements.
10. Inference requires existing parent claims and creates derivation relations.
11. Correction creates a new version and preserves lineage.
12. Contradictory claims coexist; disputed status requires explicit relation.
13. Retraction requires a reason and is terminal.
14. Verified transition requires validated evidence and respects verification time.
15. Relations require existing endpoints, distinct endpoints, and rationale.
16. Do-not-persist remains a domain directive; the library performs no storage.

## 4. Verification evidence

| Check | Command / environment | Result |
|---|---|---|
| Clean Release build with warnings as errors | CMake/Ninja, Release, `-Werror`, parallel 10 | PASS, 28/28 build steps |
| Full CTest | `/tmp/sovereign-genesis-leap003-werror-20261226` | PASS, 5/5 |
| Repeated full CTest | `ctest --repeat until-fail:50 --parallel 4` | PASS, each of 5 CTest entries passed 50 repetitions |
| Clean GCC static analyzer build | Debug, `-fanalyzer -Werror`, parallel 10 | PASS, 28/28 build steps |
| GCC analyzer CTest | Same analyzer build directory | PASS, 5/5 |
| Test scenario counts | Memory 16; governance 15; cognitive persistence 13 | PASS |
| Memory library isolation | `ar t` and `ldd memory_tests` | PASS; archive contains only `memory.cpp.o`; test binary links only standard C/C++ runtime |
| Test fixture isolation | CMake target composition | PASS; evidence-verifier fixture compiled only into `memory_tests` |
| Source hygiene | `git diff --check` | PASS |

The five CTest entries are the existing cognitive persistence unit/process-writer/process-reader checks, governance tests, and memory tests. The existing suites remain green.

## 5. Explicit limitations — not persistent or production memory

- `MemoryGraph` is process-local, in-memory, and not thread-safe. It is a domain model, not a database or retrieval engine.
- No persistence adapter is connected to `CognitiveStore`; no memory content is written to SQLite, the append-only journal, WAL, snapshots, or backups.
- No physical deletion/forgetting implementation exists. ADR-0005 defers storage until encryption/key lifecycle and backup erasure semantics are designed and tested.
- `RetentionClass`, `SensitivityClass`, and source-trust labels are metadata; they do not enforce access control, physical erasure, or authenticated source identity.
- The evidence-verifier fixture is test-only. There is no production source validator or authenticated evidence issuer. C++ type privacy is not OS-enforced isolation.
- Confidence calibration is represented as metadata; no calibration pipeline or dataset evaluation is implemented.
- No retrieval/ranking, contradiction resolution policy, memory consolidation, model integration, embedding, external ingestion, sensor input, or autonomous curiosity exists.
- No owner authentication, trusted UI, or governance enforcement is connected to memory access.
- ASan/UBSan were not run because the Dell GCC sanitizer runtimes are missing (`libasan.so.8.0.0` and `libubsan.so.1.0.0` under `/usr/lib64`); prior toolchain probes could not link. No sanitizer pass is claimed.
- Cross-platform builds beyond Dell5560/Fedora 45 remain unverified.

## 6. Acceptance interpretation

This slice implements deterministic memory-domain semantics and validates epistemic invariants. It does not implement persistent personal memory, source authentication, physical forgetting, access-control enforcement, retrieval, or model reasoning. All real-world memory ingestion and sensitive-data persistence remain disabled until their respective contracts and tests exist.
