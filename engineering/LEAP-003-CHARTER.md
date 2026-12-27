# LEAP-003 — G3 Memory Semantics & Epistemic Provenance

- **Status:** CLOSED — all in-scope criteria met, locally integrated, and post-merge verified
- **Baseline:** local `main` at `69f026f6823b75293050f4ee60039908d9c9c0653b7d42e2318344f0e749096c` after LEAP-002 closure and LEAP-003 charter commit
- **Active branch:** `leap/003-g3-memory-semantics-epistemic-provenance`
- **Platform:** Dell5560 / Fedora Linux 45
- **Resource posture:** CPU-first, bounded, C++23, no model/GPU/network dependency
- **Parent architecture:** `architecture/COGNITIVE-ARCHITECTURE-FOUNDATION.md`
- **Primary requirements:** MEM-001, EPI-001, SELF-001; supporting ACT-001 and REL-001

## 1. Objective

Implement the first typed, model-independent memory and epistemic domain layer for Sovereign. The system must distinguish what was observed, who or what supplied it, how it was derived, how certain it is, when it was valid, whether it conflicts with other claims, and what retention or owner-control rules apply.

Memory is not a flat transcript or an unqualified JSON blob. It is a governed set of versioned records and claims with provenance, epistemic status, temporal validity, sensitivity, retention intent, and correction/retraction lineage.

## 2. Scope

### 003.1 — Existing memory/persistence inventory

- Inspect `CognitiveStore`, event classes, payload/provenance fields, schema, tests, and current memory requirements.
- Identify append-only journal constraints, privacy/retention risks, and missing semantics.
- Record which behaviors are implemented, tested, or only designed.

### 003.2 — Typed memory and epistemic contracts

Define platform-neutral types for:
- memory kinds: working, episodic, semantic, procedural, and project;
- claims and versioned memory records;
- provenance origin, source reference, capture/observation time, transformation lineage, and source-trust metadata;
- epistemic status: unknown, assumption, inference, evidence-backed belief, verified knowledge, disputed, and retracted;
- optional bounded confidence representation and its calibration basis;
- temporal validity and freshness;
- sensitivity and retention class;
- support, refutation, contradiction, derivation, supersession, correction, and retraction relations.

### 003.3 — Epistemic invariants and state transitions

- Model output alone cannot create verified knowledge.
- Confidence is optional and never substitutes for evidence or epistemic status.
- Verified knowledge requires explicit evidence references and a documented verification method.
- Inference and assumption remain distinguishable from evidence-backed claims.
- Contradictory claims coexist with explicit relations; no silent overwrite or automatic winner selection.
- Owner correction creates a new version with lineage; retraction is explicit and reasoned.
- Temporal facts carry observed/valid/expiry metadata; stale claims are not silently presented as current.
- Source trust labels are metadata until authenticated by a future identity/source-validation boundary.

### 003.4 — Retention and erasure decision

- Define owner-controlled retention, correction, retraction, export, and deletion semantics.
- Decide whether the current append-only journal can safely store memory content or only references/digests.
- Record an ADR for physical erasure, tombstone behavior, encryption/key destruction, backups, and audit retention.
- Do not persist sensitive real-world memory content until the deletion/erasure model is specified and tested.

### 003.5 — CPU-first domain implementation

- Implement a separate typed memory-domain library with deterministic validation and state-transition behavior.
- Keep persistence integration separate until the retention/erasure ADR establishes a safe storage contract.
- Use synthetic fixtures only; no live personal-data ingestion.

### 003.6 — Tests, documentation, and local closure

- Add deterministic positive, negative, conflict, correction, retraction, temporal, provenance, sensitivity, and retention tests.
- Map tests to MEM-001, EPI-001, SELF-001, and applicable G2 contracts.
- Run Release `-Werror`, CTest, GCC `-fanalyzer`, and repeatable failure-mode tests.
- Update implementation records, requirements registry, project status, and handoff; commit, locally merge, and post-merge verify.

## 3. Explicit exclusions

- No language-model integration, inference adapter, embedding model, or GPU work.
- No web, sensor, camera, microphone, smartwatch, or peer-device ingestion.
- No autonomous curiosity scheduler or background research.
- No production owner authentication, cryptographic receipt signing, trusted approval UI, or executor.
- No automatic promotion of model output or external content into verified knowledge.
- No physical deletion or persistent storage of sensitive user memory until the retention/erasure ADR and tests are complete.
- No change to the historical upstream tree or original SHA-1 archive.

## 4. Acceptance criteria

- [x] Typed memory and epistemic value types compile without model/GPU/network dependencies.
- [x] Provenance is explicit and cannot be mistaken for authenticated identity.
- [x] Model-generated content alone cannot reach `VerifiedKnowledge`.
- [x] Evidence-backed belief and verified knowledge have distinct validation requirements.
- [x] Confidence is bounded, optional, and never auto-promotes epistemic status.
- [x] Contradictory claims are preserved as competing claims with explicit relations.
- [x] Corrections and retractions preserve lineage and do not silently overwrite prior claims.
- [x] Temporal validity and freshness are deterministic and tested.
- [x] Sensitivity and retention metadata are validated; no sensitive real-world data is persisted.
- [x] Append-only persistence and physical erasure constraints are explicitly resolved before any storage integration.
- [x] Relevant tests, Release `-Werror`, GCC `-fanalyzer`, and documentation traceability pass.
- [x] Self-review and implementation evidence are complete.
- [x] Local merge to `main` at `ff01162` and fresh post-merge Release `-Werror` build 28/28 plus CTest 5/5 passed.

## 5. Work parts

| Part | Deliverable | Evidence | Status |
|---|---|---|---|
| 003.1 | Existing memory/persistence inventory | `engineering/LEAP-003-GAP-INVENTORY.md`; API, schema, tests, and append-only erasure limits inspected | COMPLETE |
| 003.2 | Typed memory/epistemic contracts | `architecture/G3-MEMORY-EPISTEMIC-CONTRACTS.md`; typed model and invariants implemented | COMPLETE |
| 003.3 | Epistemic invariants and transitions | Contract sections 2–8; evidence requirements, confidence, contradiction, correction, retraction, temporal rules | COMPLETE |
| 003.4 | Retention/erasure ADR | `decisions/ADR-0005-memory-persistence-and-erasure-deferral.md`; persistence deferred until erasure semantics are tested | COMPLETE |
| 003.5 | CPU-first typed memory library | `core/memory/`; 16 deterministic scenarios; pure in-memory domain library | COMPLETE |
| 003.6 | Verification and local integration | Release `-Werror` 28/28; CTest 5/5 repeated 50x; GCC `-fanalyzer -Werror` 28/28 and CTest 5/5; local merge `ff01162`; post-merge build 28/28 and CTest 5/5 | COMPLETE |

## 6. Dependencies and risks

- LEAP-001 G2 contracts and LEAP-002 logical governance core are locally integrated and tested.
- `CognitiveStore` currently stores generic JSON state and an append-only event journal; its source/trust fields are caller-provided metadata, not authenticated identity.
- The append-only journal's tamper-evidence and owner-controlled deletion/forgetting have different goals. Do not resolve this by silently mutating the journal or by claiming tombstones physically erase data.
- Memory semantics must remain independent of any specific model, OS substrate, database, or cloud service.

## 7. Verification standard

Project-owned automated tests, objective checks, and documented self-review are sufficient for acceptance. Independent review is not required. Tests must accurately state their scope and limitations; no production security, data-erasure, or calibration claim may exceed the evidence.
