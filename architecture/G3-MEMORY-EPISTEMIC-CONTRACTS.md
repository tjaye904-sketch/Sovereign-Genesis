# G3 Memory & Epistemic Contracts — LEAP-003

- **Status:** IMPLEMENTED DOMAIN SLICE — typed in-memory model and validation; persistence remains deferred
- **Version:** 0.1.0
- **Parent:** `engineering/LEAP-003-CHARTER.md`
- **Requirements:** MEM-001, EPI-001, SELF-001

## 1. Purpose and boundary

Define typed, model-independent memory records and claims that preserve provenance, evidence, epistemic status, uncertainty, temporal validity, sensitivity, retention intent, and correction/retraction lineage. This is a domain contract, not a database schema or an automatic ingestion pipeline.

The implemented first slice is a pure CPU-first C++ domain library in `core/memory/`. It does not persist data, ingest live personal information, invoke models, or authorize actions. Verification evidence and limitations are in `implementation/G3-MEMORY-EPISTEMIC-RECORD.md`. Persistence integration is deferred until owner-controlled retention and erasure semantics are decided and tested.

## 2. Non-negotiable invariants

1. A memory record is not automatically a true claim. Stored, observed, inferred, assumed, and verified are distinct states.
2. Provenance is explicit. Source IDs and trust labels remain metadata unless a separate trusted source-validation boundary authenticates them.
3. Model-generated content alone cannot create `VerifiedKnowledge`.
4. Evidence-backed belief and verified knowledge have distinct requirements; a confidence score cannot substitute for evidence.
5. Confidence is optional, bounded, and carries its basis. It never automatically promotes epistemic status.
6. Contradictory claims coexist as separately identified claims with explicit relations. The system does not silently overwrite or choose a winner.
7. Correction creates a new version with lineage. Retraction is explicit, reasoned, and preserved as a state transition in the domain model.
8. Temporal validity is distinct from capture time. A stale fact is not silently presented as current.
9. Sensitivity and retention are explicit metadata. A retention label is not a guarantee of physical erasure.
10. Owner intent and correction are not inferred from presence, silence, biometrics, physiology, model output, or system preference.
11. No sensitive real-world memory content is persisted until the retention/erasure contract is implemented and tested.

## 3. Typed vocabulary

| Type | Meaning | Validation rule |
|---|---|---|
| `MemoryId` | Stable opaque record identifier | Nonempty, bounded, unique within a registry |
| `MemoryKind` | Working, episodic, semantic, procedural, or project memory | Explicit enum; no free-form kind string |
| `MemoryRecord` | Versioned memory item with content and semantic metadata | Must pass all field and status invariants |
| `ClaimId` | Stable identity for a proposition across revisions | Explicit; separate from record version |
| `ProvenanceOrigin` | Owner-provided, system-observed, external-source, model-generated, derived, or imported | Origin is descriptive metadata, not authentication |
| `SourceTrust` | Unverified, owner-asserted, source-validated, corroborated | Must not be promoted by a model or caller string alone |
| `EvidenceRef` | Evidence identity, source, locator, capture time, validation state, verification method | Required for evidence-backed/verified states |
| `EpistemicStatus` | Unknown, assumption, inference, evidence-backed belief, verified knowledge, disputed, retracted | Transitions are explicit and validated |
| `ConfidenceEstimate` | Optional 0–10,000 basis-point estimate with basis/calibration metadata | Bounded; cannot substitute for evidence or status |
| `TemporalValidity` | Observed-at, valid-from, optional valid-until/expiry | Ordered and deterministic; no implicit freshness |
| `SensitivityClass` | Public, internal, personal, sensitive, restricted | Explicit; does not itself enforce access control |
| `RetentionClass` | Do-not-persist, ephemeral, session, durable, owner-controlled | Explicit; does not itself erase data |
| `MemoryRelation` | Supports, refutes, contradicts, derived-from, supersedes, corrects | Directed, typed relation with explicit endpoints |
| `MemoryRevision` | New version linked to prior record/claim | Must preserve predecessor identity and reason |

## 4. Provenance and evidence

A provenance envelope records origin, source identifier/reference, capture time, observation time, method, and ordered transformations. It must distinguish:

- a direct owner statement;
- a system observation;
- an external document or service;
- model-generated text;
- an inference derived from other claims;
- imported historical material.

The implementation represents validation results as opaque `EvidenceVerification` values bound to the complete evidence reference, validation method, and verification time. Their constructor is private; LEAP-003 currently supplies only a guarded test fixture. A production source-verification service is not implemented. A `SourceTrust` value is a claim about source handling, not proof of identity. Authenticated source identity belongs to a future identity/source-validation boundary. The domain model must never convert caller-supplied `trust_label="verified"` into verified knowledge.

An `EvidenceRef` identifies a concrete supporting or contradicting item. `EvidenceValidation` is explicit and records the validation method and result. Evidence may be invalidated or superseded without deleting the historical claim that relied on it.

## 5. Epistemic status requirements

| Status | Minimum requirements | Prohibited inference |
|---|---|---|
| `Unknown` | Explicitly unknown or not yet established | Must not be represented as a negative fact |
| `Assumption` | Explicit assumption rationale | Must not be described as evidence-backed |
| `Inference` | Derivation method and parent claim/evidence references | Must not be presented as direct observation |
| `EvidenceBackedBelief` | At least one explicit evidence reference and rationale | Evidence presence alone does not mean verified |
| `VerifiedKnowledge` | At least one validated evidence reference, documented verification method, and no model-only basis | Confidence score, repetition, or fluent model output cannot satisfy this state |
| `Disputed` | Explicit conflict/refutation relation or recorded counter-evidence | No automatic winner selection |
| `Retracted` | Explicit retraction reason and lineage to the prior claim | Retraction is terminal for that revision; reinstatement creates a new revision with new evidence |

Allowed status transitions are explicit and reasoned. A record may be downgraded when counter-evidence invalidates its previous status. No background process may silently promote an epistemic state.

## 6. Confidence and calibration

Confidence is optional. When present it is represented as integer basis points from 0 to 10,000 to avoid floating-point ambiguity. The value must include whether it is an uncalibrated estimate or empirically calibrated, plus a method identifier. Empirical calibration additionally records the evaluation-set/reference and sample count.

Confidence does not change `EpistemicStatus`, does not prove truth, and must not be displayed with more precision than its calibration supports. A high confidence estimate cannot promote an assumption or inference to verified knowledge.

## 7. Contradiction, correction, and retraction

A contradiction is a relation between claims, not a destructive update. Both claims remain addressable, with provenance, evidence, temporal validity, and status. Resolution requires an explicit reasoned transition; the system may retain unresolved disagreement.

A correction creates a new record revision and a `Corrects`/`Supersedes` relation. The previous version remains available to the domain model as historical context. A retraction creates an explicit retraction record with a reason and lineage. Reinstatement is a new revision, never an unlogged reversal.

These are logical history semantics only. They do not imply that the underlying bytes can be physically erased from persistent storage.

## 8. Temporal validity

Capture/observation time, claim-valid-from, and claim-valid-until are separate. Time values use a monotonic representation for validation and an explicit wall-clock provenance value for display/audit. A claim with an expired validity interval is stale, not automatically false. A claim with unknown temporal bounds must be labelled as such.

The domain implementation uses injected timestamps for deterministic tests. It does not claim a trusted clock source.

## 9. Sensitivity and retention

Sensitivity classification and retention class are separate dimensions. A sensitive record may be ephemeral; a public record may be owner-controlled. Access-control enforcement is not implemented by these metadata values.

The domain model supports explicit retention intent and deletion request semantics, but physical deletion is deferred. No implementation may claim that a tombstone, hidden flag, or removal from an in-memory index erases a payload from SQLite, WAL, backups, snapshots, or exported bundles.

## 10. Persistence boundary

`CognitiveStore` is currently an append-only event journal plus a singleton JSON state document. Its journal triggers intentionally reject ordinary update/delete. Directly placing sensitive memory payloads in that journal would conflict with owner-controlled physical erasure. Therefore LEAP-003 initially implements only typed domain values and validation; it does not add a persistence adapter or write real memory content to the journal.

Any future storage adapter must have a separate ADR covering encryption/key lifecycle, WAL/snapshot/backup erasure, tombstones, audit retention, crash recovery, export/import, and failure semantics.

## 11. Test obligations

- Valid/invalid memory kinds, IDs, provenance, evidence references, and time intervals.
- Model-generated-only evidence cannot produce verified knowledge.
- Verified knowledge requires validated evidence and a verification method.
- Confidence range and calibration metadata are enforced; confidence does not promote status.
- Inference requires derivation lineage; assumptions remain labelled.
- Contradictions preserve both claims and their provenance.
- Corrections and retractions preserve version lineage and reasons.
- Stale/expired temporal facts are distinguishable from false facts.
- Sensitivity and retention metadata are explicit and bounded.
- No persistent writes or sensitive-data ingestion occur in this slice.
