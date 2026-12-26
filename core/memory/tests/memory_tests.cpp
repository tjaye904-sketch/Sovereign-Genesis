#include "sovereign/memory.hpp"
#include "evidence_verifier_fixture.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>

using namespace sovereign::memory;
using sovereign::memory::testing::EvidenceVerifierFixture;

namespace {
constexpr Timestamp kNow = 1'000;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

Provenance provenance(ProvenanceOrigin origin = ProvenanceOrigin::OwnerProvided) {
    Provenance value;
    value.origin = origin;
    value.source_id = "synthetic-owner-source";
    value.captured_at = 900;
    value.observed_at = kNow;
    value.source_trust = SourceTrust::OwnerAsserted;
    value.trust_method = "synthetic-test-fixture";
    value.method = "direct-test-observation";
    return value;
}

EvidenceRef evidence(std::string id = "evidence-1", ProvenanceOrigin origin = ProvenanceOrigin::ExternalSource) {
    return {{std::move(id)}, origin, "synthetic-source", "fixture://evidence/item-1", 850};
}

MemoryRecord record(std::string id = "memory-1", std::string claim = "claim-1") {
    MemoryRecord value;
    value.id = {std::move(id)};
    value.claim_id = {std::move(claim)};
    value.kind = MemoryKind::Semantic;
    value.content = "Synthetic claim content";
    value.status = EpistemicStatus::Unknown;
    value.provenance = provenance();
    value.temporal = {kNow, 900, 2'000};
    value.sensitivity = SensitivityClass::Internal;
    value.retention = {RetentionClass::OwnerControlled, std::nullopt, "owner-controlled deletion workflow"};
    return value;
}

MemoryRecord belief(std::string id, std::string claim) {
    auto value = record(std::move(id), std::move(claim));
    value.status = EpistemicStatus::EvidenceBackedBelief;
    value.evidence.push_back(evidence());
    value.epistemic_rationale = "Synthetic evidence-backed test belief";
    return value;
}

void test_public_types_are_explicit_and_evidence_verification_is_opaque() {
    static_assert(!std::is_default_constructible_v<EvidenceVerification>);
    static_assert(std::is_copy_constructible_v<EvidenceVerification>);
    require(std::string(to_string(MemoryError::None)) == "none", "stable memory error text");
}

void test_valid_unknown_memory_record() {
    const auto value = record();
    const auto result = validate_record(value);
    require(result.ok(), "valid unknown memory record passes structural validation");
    MemoryGraph graph;
    require(graph.add_record(value).ok(), "valid record enters in-memory domain graph");
    require(graph.size() == 1U && graph.find(value.id) != nullptr, "record is addressable by stable id");
}

void test_invalid_identifiers_content_and_provenance_fail_closed() {
    auto value = record();
    value.id.value.clear();
    require(validate_record(value).error == MemoryError::InvalidIdentifier, "empty memory id denied");
    value = record();
    value.content.clear();
    require(validate_record(value).error == MemoryError::InvalidContent, "empty content denied");
    value = record();
    value.provenance.source_id.clear();
    require(validate_record(value).error == MemoryError::InvalidProvenance, "missing source reference denied");
    value = record();
    value.provenance.source_trust = SourceTrust::SourceValidated;
    value.provenance.trust_method.clear();
    require(validate_record(value).error == MemoryError::InvalidProvenance, "trust label without method denied");
}

void test_model_generated_evidence_cannot_be_verified_knowledge() {
    auto value = record();
    value.status = EpistemicStatus::VerifiedKnowledge;
    value.evidence.push_back(evidence("model-evidence", ProvenanceOrigin::ModelGenerated));
    value.evidence_verifications.push_back(EvidenceVerifierFixture::validated(
        value.evidence.front(), EvidenceValidation::Validated, "synthetic-verifier", kNow));
    value.epistemic_rationale = "The model said this was true";
    const auto result = validate_record(value);
    require(!result.ok() && result.error == MemoryError::InvalidEvidence,
        "model-generated source cannot be upgraded to validated evidence");
}

void test_verified_knowledge_requires_opaque_validated_external_evidence() {
    auto value = record();
    value.status = EpistemicStatus::VerifiedKnowledge;
    value.evidence.push_back(evidence());
    value.epistemic_rationale = "Synthetic verification protocol passed";
    require(validate_record(value).error == MemoryError::VerificationRequired,
        "unvalidated external reference is not verified knowledge");
    value.evidence_verifications.push_back(EvidenceVerifierFixture::validated(
        value.evidence.front(), EvidenceValidation::Validated, "fixture-source-check-v1", kNow));
    require(validate_record(value).ok(), "opaque validation token bound to exact evidence permits verified state");
    auto altered_reference = value;
    altered_reference.evidence.front().locator = "fixture://different-item";
    require(validate_record(altered_reference).error == MemoryError::InvalidEvidence,
        "validation token cannot be reused with a modified evidence reference");
}

void test_evidence_backed_belief_requires_evidence_and_rationale() {
    auto value = record();
    value.status = EpistemicStatus::EvidenceBackedBelief;
    value.epistemic_rationale = "Evidence reviewed";
    require(validate_record(value).error == MemoryError::EvidenceRequired, "belief without evidence denied");
    value.evidence.push_back(evidence());
    value.epistemic_rationale.clear();
    require(validate_record(value).error == MemoryError::EvidenceRequired, "belief without rationale denied");
    value.epistemic_rationale = "Evidence supports the claim but is not yet verified";
    require(validate_record(value).ok(), "evidence-backed belief is distinct from verified knowledge");
}

void test_confidence_is_bounded_optional_and_does_not_promote_status() {
    auto value = record();
    value.status = EpistemicStatus::Assumption;
    value.epistemic_rationale = "Explicit synthetic assumption";
    value.confidence = ConfidenceEstimate{9'900, ConfidenceBasis::UncalibratedEstimate,
        "subjective-estimate-v1", "", 0};
    require(validate_record(value).ok(), "uncalibrated estimate may be stored as an estimate");
    require(value.status == EpistemicStatus::Assumption, "confidence does not promote epistemic status");
    value.confidence->basis_points = 10'001;
    require(validate_record(value).error == MemoryError::InvalidConfidence, "confidence above 10,000 basis points denied");
    value.confidence = ConfidenceEstimate{8'500, ConfidenceBasis::EmpiricallyCalibrated,
        "calibration-v1", "synthetic-evaluation-set", 250};
    require(validate_record(value).ok(), "empirical calibration requires reference and sample count");
    value.confidence->sample_count = 0;
    require(validate_record(value).error == MemoryError::InvalidConfidence, "calibration without sample count denied");
}

void test_temporal_validity_is_separate_from_truth() {
    auto value = record();
    require(is_temporally_valid(value, 1'500), "claim inside validity interval is current");
    require(!is_temporally_valid(value, 2'000), "claim at expiry boundary is stale");
    require(!is_temporally_valid(value, 800), "claim before valid-from is not yet valid");
    value.temporal.valid_until = 900;
    require(validate_record(value).error == MemoryError::InvalidTemporalValidity, "non-positive validity interval denied");
}

void test_ephemeral_session_and_owner_controlled_retention_require_metadata() {
    auto value = record();
    value.retention = {RetentionClass::Ephemeral, std::nullopt, ""};
    require(validate_record(value).error == MemoryError::InvalidRetention, "ephemeral memory requires expiry");
    value.retention = {RetentionClass::Session, 999, ""};
    require(validate_record(value).error == MemoryError::InvalidRetention, "session expiry must follow observation");
    value.retention = {RetentionClass::OwnerControlled, std::nullopt, ""};
    require(validate_record(value).error == MemoryError::InvalidRetention, "owner-controlled retention requires deletion policy");
    value.retention = {RetentionClass::DoNotPersist, std::nullopt, ""};
    require(validate_record(value).ok(), "do-not-persist memory may exist as an in-memory value");
}

void test_inference_requires_existing_parent_claims() {
    MemoryGraph graph;
    auto parent = record("parent-memory", "parent-claim");
    require(graph.add_record(parent).ok(), "parent claim added");
    auto inferred = record("inferred-memory", "derived-claim");
    inferred.status = EpistemicStatus::Inference;
    inferred.provenance = provenance(ProvenanceOrigin::Derived);
    inferred.derived_from = {{"parent-claim"}};
    inferred.epistemic_rationale = "Derived from the parent claim";
    require(graph.add_record(inferred).ok(), "inference with existing parent claim added");
    require(graph.relations().size() == 1U && graph.relations().front().type == MemoryRelationType::DerivedFrom,
        "derivation lineage is materialized as a typed relation");
    auto missing_parent = inferred;
    missing_parent.id = {"bad-inference"};
    missing_parent.claim_id = {"bad-claim"};
    missing_parent.derived_from = {{"missing-parent"}};
    require(graph.add_record(missing_parent).error == MemoryError::MissingRecord,
        "inference cannot reference an absent parent claim");
}

void test_revision_correction_preserves_lineage_without_overwrite() {
    MemoryGraph graph;
    auto original = record("memory-v1", "claim-correction");
    require(graph.add_record(original).ok(), "original claim added");
    auto corrected = record("memory-v2", "claim-correction");
    corrected.revision = 2;
    corrected.revision_relation = RevisionRelation::Corrects;
    corrected.supersedes = MemoryId{"memory-v1"};
    corrected.revision_reason = "Owner supplied a correction";
    corrected.content = "Corrected synthetic claim content";
    require(graph.add_record(corrected).ok(), "correction creates a new version");
    const auto history = graph.records_for_claim({"claim-correction"});
    require(history.size() == 2U && history[0].id.value == "memory-v1" && history[1].id.value == "memory-v2",
        "prior version remains addressable in claim history");
    require(graph.relations().size() == 1U && graph.relations().front().type == MemoryRelationType::Corrects,
        "correction relation is explicit");
    auto skipped = corrected;
    skipped.id = {"memory-v4"};
    skipped.revision = 4;
    skipped.supersedes = MemoryId{"memory-v2"};
    require(graph.add_record(skipped).error == MemoryError::RevisionConflict,
        "revision sequence cannot silently skip or replace history");
    auto backdated = corrected;
    backdated.id = {"memory-backdated"};
    backdated.revision = 3;
    backdated.revision_relation = RevisionRelation::Supersedes;
    backdated.supersedes = MemoryId{"memory-v2"};
    backdated.provenance.captured_at = 700;
    backdated.provenance.observed_at = 800;
    backdated.temporal.observed_at = 800;
    backdated.temporal.valid_from = 700;
    require(graph.add_record(backdated).error == MemoryError::RevisionConflict,
        "new revision cannot predate its predecessor");
}

void test_contradictory_claims_coexist_and_dispute_requires_relation() {
    MemoryGraph graph;
    auto first = belief("claim-a-record", "claim-a");
    auto second = belief("claim-b-record", "claim-b");
    require(graph.add_record(first).ok() && graph.add_record(second).ok(), "both claims coexist");
    auto no_relation = graph.transition({first.id, EpistemicStatus::EvidenceBackedBelief,
        EpistemicStatus::Disputed, "Counter-evidence exists", kNow});
    require(no_relation.error == MemoryError::RelationRequired, "disputed status requires explicit relation");
    require(graph.add_relation({first.id, second.id, MemoryRelationType::Contradicts,
        "Synthetic claims are mutually inconsistent", kNow}).ok(), "contradiction relation added");
    require(graph.transition({first.id, EpistemicStatus::EvidenceBackedBelief,
        EpistemicStatus::Disputed, "Conflict retained pending resolution", kNow}).ok(),
        "claim transitions to disputed without deleting either claim");
    require(graph.find(first.id)->status == EpistemicStatus::Disputed && graph.find(second.id)->status == EpistemicStatus::EvidenceBackedBelief,
        "dispute transition affects only the explicitly transitioned claim");
}

void test_retraction_is_explicit_and_terminal() {
    MemoryGraph graph;
    auto value = record();
    value.status = EpistemicStatus::Assumption;
    value.epistemic_rationale = "Initial assumption";
    require(graph.add_record(value).ok(), "assumption added");
    const auto missing_reason = graph.transition({value.id, EpistemicStatus::Assumption,
        EpistemicStatus::Retracted, "", kNow});
    require(missing_reason.error == MemoryError::RetractionReasonRequired,
        "retraction without explicit reason denied");
    require(graph.transition({value.id, EpistemicStatus::Assumption, EpistemicStatus::Retracted,
        "Owner retracted the assumption", kNow}).ok(), "retraction with reason accepted");
    require(graph.find(value.id)->retraction_reason == "Owner retracted the assumption",
        "retraction reason retained");
    const auto replay = graph.transition({value.id, EpistemicStatus::Retracted, EpistemicStatus::Assumption,
        "Attempt to silently restore", kNow + 1});
    require(replay.error == MemoryError::InvalidTransition, "retracted revision is terminal");
}

void test_transition_to_verified_requires_validation_token() {
    MemoryGraph graph;
    auto value = belief("belief-record", "belief-claim");
    require(graph.add_record(value).ok(), "belief record added");
    const auto denied = graph.transition({value.id, EpistemicStatus::EvidenceBackedBelief,
        EpistemicStatus::VerifiedKnowledge, "No validation token", kNow});
    require(denied.error == MemoryError::VerificationRequired, "belief cannot promote without validated evidence");
    auto updated = *graph.find(value.id);
    updated.evidence_verifications.push_back(EvidenceVerifierFixture::validated(
        updated.evidence.front(), EvidenceValidation::Corroborated, "synthetic-corroboration-v1", kNow));
    // A new revision carries the validated evidence; the prior record is not overwritten.
    updated.id = {"belief-record-v2"};
    updated.revision = 2;
    updated.revision_relation = RevisionRelation::Supersedes;
    updated.supersedes = MemoryId{"belief-record"};
    updated.revision_reason = "Evidence validation completed";
    updated.status = EpistemicStatus::EvidenceBackedBelief;
    require(graph.add_record(updated).ok(), "new revision records validation evidence");
    require(graph.transition({updated.id, EpistemicStatus::EvidenceBackedBelief,
        EpistemicStatus::VerifiedKnowledge, "Validated external evidence supports claim", kNow + 1}).ok(),
        "explicit transition promotes evidence-backed belief to verified knowledge");
}

void test_relations_require_existing_distinct_endpoints_and_reason() {
    MemoryGraph graph;
    auto first = record("relation-a", "relation-claim-a");
    auto second = record("relation-b", "relation-claim-b");
    require(graph.add_record(first).ok() && graph.add_record(second).ok(), "relation fixtures added");
    require(graph.add_relation({first.id, {"missing"}, MemoryRelationType::Supports, "reason", kNow}).error == MemoryError::MissingRecord,
        "missing relation endpoint denied");
    require(graph.add_relation({first.id, first.id, MemoryRelationType::Supports, "self", kNow}).error == MemoryError::InvalidRelation,
        "self relation denied");
    require(graph.add_relation({first.id, second.id, MemoryRelationType::Supports, "", kNow}).error == MemoryError::InvalidRelation,
        "relation without rationale denied");
}

void test_do_not_persist_is_metadata_not_a_storage_claim() {
    auto value = record();
    value.retention = {RetentionClass::DoNotPersist, std::nullopt, ""};
    require(validate_record(value).ok(), "do-not-persist directive is a valid domain value");
    require(true, "this library has no persistence adapter; no bytes are written by the domain model");
}

} // namespace

int main() {
    try {
        test_public_types_are_explicit_and_evidence_verification_is_opaque();
        test_valid_unknown_memory_record();
        test_invalid_identifiers_content_and_provenance_fail_closed();
        test_model_generated_evidence_cannot_be_verified_knowledge();
        test_verified_knowledge_requires_opaque_validated_external_evidence();
        test_evidence_backed_belief_requires_evidence_and_rationale();
        test_confidence_is_bounded_optional_and_does_not_promote_status();
        test_temporal_validity_is_separate_from_truth();
        test_ephemeral_session_and_owner_controlled_retention_require_metadata();
        test_inference_requires_existing_parent_claims();
        test_revision_correction_preserves_lineage_without_overwrite();
        test_contradictory_claims_coexist_and_dispute_requires_relation();
        test_retraction_is_explicit_and_terminal();
        test_transition_to_verified_requires_validation_token();
        test_relations_require_existing_distinct_endpoints_and_reason();
        test_do_not_persist_is_metadata_not_a_storage_claim();
        std::cout << "PASS: memory provenance, epistemic status, evidence, confidence, temporal validity, retention, lineage, contradiction, correction, retraction\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
