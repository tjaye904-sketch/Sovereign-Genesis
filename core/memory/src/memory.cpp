#include "sovereign/memory.hpp"

#include <algorithm>
#include <limits>
#include <set>
#include <utility>

namespace sovereign::memory {
namespace {

constexpr std::size_t kMaximumIdentifierBytes = 128U;
constexpr std::size_t kMaximumContentBytes = 65'536U;
constexpr std::size_t kMaximumEvidence = 64U;
constexpr std::size_t kMaximumTransformations = 64U;
constexpr std::size_t kMaximumRelations = 50'000U;
constexpr std::size_t kMaximumTransitions = 100'000U;
constexpr std::size_t kMaximumRecords = 10'000U;

ValidationResult fail(MemoryError error, std::string message) {
    return {error, std::move(message)};
}

bool nonempty(const std::string& value, std::size_t maximum = 256U) {
    return !value.empty() && value.size() <= maximum;
}

bool valid_enum(MemoryKind value) {
    const auto raw = static_cast<unsigned int>(value);
    return raw >= static_cast<unsigned int>(MemoryKind::Working) && raw <= static_cast<unsigned int>(MemoryKind::Project);
}
bool valid_enum(ProvenanceOrigin value) {
    const auto raw = static_cast<unsigned int>(value);
    return raw >= static_cast<unsigned int>(ProvenanceOrigin::OwnerProvided) && raw <= static_cast<unsigned int>(ProvenanceOrigin::Imported);
}
bool valid_enum(SourceTrust value) {
    const auto raw = static_cast<unsigned int>(value);
    return raw >= static_cast<unsigned int>(SourceTrust::Unverified) && raw <= static_cast<unsigned int>(SourceTrust::Corroborated);
}
bool valid_enum(EvidenceValidation value) {
    const auto raw = static_cast<unsigned int>(value);
    return raw >= static_cast<unsigned int>(EvidenceValidation::Unvalidated) && raw <= static_cast<unsigned int>(EvidenceValidation::Corroborated);
}
bool valid_enum(EpistemicStatus value) {
    const auto raw = static_cast<unsigned int>(value);
    return raw >= static_cast<unsigned int>(EpistemicStatus::Unknown) && raw <= static_cast<unsigned int>(EpistemicStatus::Retracted);
}
bool valid_enum(SensitivityClass value) {
    const auto raw = static_cast<unsigned int>(value);
    return raw >= static_cast<unsigned int>(SensitivityClass::Public) && raw <= static_cast<unsigned int>(SensitivityClass::Restricted);
}
bool valid_enum(RetentionClass value) {
    const auto raw = static_cast<unsigned int>(value);
    return raw >= static_cast<unsigned int>(RetentionClass::DoNotPersist) && raw <= static_cast<unsigned int>(RetentionClass::OwnerControlled);
}
bool valid_enum(RevisionRelation value) {
    const auto raw = static_cast<unsigned int>(value);
    return raw >= static_cast<unsigned int>(RevisionRelation::Initial) && raw <= static_cast<unsigned int>(RevisionRelation::Corrects);
}
bool valid_enum(MemoryRelationType value) {
    const auto raw = static_cast<unsigned int>(value);
    return raw >= static_cast<unsigned int>(MemoryRelationType::Supports) && raw <= static_cast<unsigned int>(MemoryRelationType::Corrects);
}

bool has_validated_evidence(const MemoryRecord& record) {
    return std::any_of(record.evidence_verifications.begin(), record.evidence_verifications.end(),
        [&](const EvidenceVerification& verification) {
            const auto evidence = std::find_if(record.evidence.begin(), record.evidence.end(),
                [&](const EvidenceRef& candidate) { return candidate.id == verification.evidence_id(); });
            return evidence != record.evidence.end() && *evidence == verification.evidence() &&
                evidence->origin != ProvenanceOrigin::ModelGenerated &&
                verification.validation() != EvidenceValidation::Unvalidated &&
                nonempty(verification.method(), 512U) && verification.verified_at() >= evidence->captured_at &&
                verification.verified_at() <= record.provenance.observed_at;
        });
}

bool contains_claim(const std::vector<ClaimId>& claims, const ClaimId& wanted) {
    return std::find(claims.begin(), claims.end(), wanted) != claims.end();
}

bool allowed_transition(EpistemicStatus from, EpistemicStatus to) {
    switch (from) {
    case EpistemicStatus::Unknown:
        return to == EpistemicStatus::Assumption || to == EpistemicStatus::Inference ||
            to == EpistemicStatus::EvidenceBackedBelief;
    case EpistemicStatus::Assumption:
        return to == EpistemicStatus::Inference || to == EpistemicStatus::EvidenceBackedBelief ||
            to == EpistemicStatus::Disputed || to == EpistemicStatus::Retracted;
    case EpistemicStatus::Inference:
        return to == EpistemicStatus::EvidenceBackedBelief || to == EpistemicStatus::VerifiedKnowledge ||
            to == EpistemicStatus::Disputed || to == EpistemicStatus::Retracted;
    case EpistemicStatus::EvidenceBackedBelief:
        return to == EpistemicStatus::VerifiedKnowledge || to == EpistemicStatus::Disputed ||
            to == EpistemicStatus::Retracted;
    case EpistemicStatus::VerifiedKnowledge:
        return to == EpistemicStatus::EvidenceBackedBelief || to == EpistemicStatus::Disputed ||
            to == EpistemicStatus::Retracted;
    case EpistemicStatus::Disputed:
        return to == EpistemicStatus::EvidenceBackedBelief || to == EpistemicStatus::VerifiedKnowledge ||
            to == EpistemicStatus::Retracted;
    case EpistemicStatus::Retracted:
        return false;
    }
    return false;
}

} // namespace

ValidationResult validate_record(const MemoryRecord& record) {
    if (!nonempty(record.id.value, kMaximumIdentifierBytes) ||
        !nonempty(record.claim_id.value, kMaximumIdentifierBytes))
        return fail(MemoryError::InvalidIdentifier, "memory and claim identifiers must be nonempty and bounded");
    if (!valid_enum(record.kind) || record.content.empty() || record.content.size() > kMaximumContentBytes)
        return fail(MemoryError::InvalidContent, "memory kind or content is invalid");
    if (!valid_enum(record.provenance.origin) || !valid_enum(record.provenance.source_trust) ||
        !nonempty(record.provenance.source_id) || record.provenance.captured_at < 0 ||
        record.provenance.observed_at < 0 || record.provenance.captured_at > record.provenance.observed_at ||
        !nonempty(record.provenance.method, 512U) ||
        record.provenance.transformations.size() > kMaximumTransformations)
        return fail(MemoryError::InvalidProvenance, "provenance envelope is incomplete or invalid");
    if (record.provenance.source_trust != SourceTrust::Unverified &&
        !nonempty(record.provenance.trust_method, 512U))
        return fail(MemoryError::InvalidProvenance, "non-default source trust requires an explicit trust method");
    for (const auto& step : record.provenance.transformations) {
        if (!nonempty(step, 512U)) return fail(MemoryError::InvalidProvenance, "provenance transformation is empty or oversized");
    }
    if (record.evidence.size() > kMaximumEvidence)
        return fail(MemoryError::InvalidEvidence, "evidence reference count exceeds limit");
    std::set<std::string> evidence_ids;
    for (const auto& evidence : record.evidence) {
        if (!nonempty(evidence.id.value, kMaximumIdentifierBytes) || !valid_enum(evidence.origin) ||
            !nonempty(evidence.source_id) || evidence.captured_at < 0 ||
            evidence.captured_at > record.provenance.observed_at ||
            !evidence_ids.insert(evidence.id.value).second)
            return fail(MemoryError::InvalidEvidence, "evidence reference is incomplete, invalid, or duplicated");
    }
    if (record.evidence_verifications.size() > kMaximumEvidence)
        return fail(MemoryError::InvalidEvidence, "evidence verification count exceeds limit");
    std::set<std::string> verification_ids;
    for (const auto& verification : record.evidence_verifications) {
        if (!valid_enum(verification.validation()) || verification.validation() == EvidenceValidation::Unvalidated ||
            !nonempty(verification.evidence_id().value, kMaximumIdentifierBytes) ||
            !nonempty(verification.method(), 512U) || verification.verified_at() < 0 ||
            !evidence_ids.contains(verification.evidence_id().value) ||
            !verification_ids.insert(verification.evidence_id().value).second)
            return fail(MemoryError::InvalidEvidence, "evidence verification is invalid, duplicated, or has no matching evidence");
        const auto source = std::find_if(record.evidence.begin(), record.evidence.end(), [&](const EvidenceRef& item) {
            return item.id == verification.evidence_id();
        });
        if (source == record.evidence.end() || *source != verification.evidence() ||
            source->origin == ProvenanceOrigin::ModelGenerated || verification.verified_at() < source->captured_at ||
            verification.verified_at() > record.provenance.observed_at)
            return fail(MemoryError::InvalidEvidence, "model-generated evidence cannot self-validate");
    }
    if (record.confidence) {
        const auto& confidence = *record.confidence;
        if (confidence.basis_points > 10'000U || !nonempty(confidence.method, 512U))
            return fail(MemoryError::InvalidConfidence, "confidence must be bounded and include its method");
        if (confidence.basis == ConfidenceBasis::EmpiricallyCalibrated) {
            if (!nonempty(confidence.calibration_reference, 512U) || confidence.sample_count == 0U)
                return fail(MemoryError::InvalidConfidence, "empirical calibration requires a reference and sample count");
        } else if (confidence.basis != ConfidenceBasis::UncalibratedEstimate ||
                   confidence.sample_count != 0U || !confidence.calibration_reference.empty()) {
            return fail(MemoryError::InvalidConfidence, "uncalibrated estimate cannot claim calibration metadata");
        }
    }
    if (record.temporal.observed_at < 0 || record.temporal.observed_at != record.provenance.observed_at ||
        record.temporal.valid_from < 0 ||
        (record.temporal.valid_until && *record.temporal.valid_until <= record.temporal.valid_from))
        return fail(MemoryError::InvalidTemporalValidity, "temporal validity interval is invalid");
    if (!valid_enum(record.sensitivity))
        return fail(MemoryError::InvalidSensitivity, "sensitivity enum is invalid");
    if (!valid_enum(record.retention.retention))
        return fail(MemoryError::InvalidRetention, "retention enum is invalid");
    if ((record.retention.retention == RetentionClass::Ephemeral ||
         record.retention.retention == RetentionClass::Session) &&
        (!record.retention.expires_at || *record.retention.expires_at <= record.provenance.observed_at))
        return fail(MemoryError::InvalidRetention, "ephemeral/session retention requires expiry after observation");
    if (record.retention.expires_at && *record.retention.expires_at <= record.provenance.observed_at)
        return fail(MemoryError::InvalidRetention, "retention expiry must be after observation");
    if (record.retention.retention == RetentionClass::OwnerControlled &&
        !nonempty(record.retention.owner_deletion_policy, 512U))
        return fail(MemoryError::InvalidRetention, "owner-controlled retention requires an explicit deletion policy");
    if (!valid_enum(record.status) || !valid_enum(record.revision_relation) || record.revision == 0U)
        return fail(MemoryError::InvalidEpistemicStatus, "epistemic status or revision metadata is invalid");
    if (record.revision == 1U) {
        if (record.revision_relation != RevisionRelation::Initial || record.supersedes || !record.revision_reason.empty())
            return fail(MemoryError::RevisionConflict, "initial revision cannot declare a predecessor");
    } else if (record.revision_relation == RevisionRelation::Initial || !record.supersedes ||
               !nonempty(record.revision_reason, 1024U)) {
        return fail(MemoryError::RevisionConflict, "later revision requires a predecessor, relation, and reason");
    }
    if (record.status == EpistemicStatus::Assumption && !nonempty(record.epistemic_rationale, 1024U))
        return fail(MemoryError::InvalidEpistemicStatus, "assumption requires an explicit rationale");
    if (record.derived_from.size() > kMaximumEvidence)
        return fail(MemoryError::InvalidEpistemicStatus, "derived-from claim count exceeds limit");
    std::set<std::string> parent_ids;
    for (const auto& parent : record.derived_from) {
        if (!nonempty(parent.value, kMaximumIdentifierBytes) || !parent_ids.insert(parent.value).second ||
            parent == record.claim_id)
            return fail(MemoryError::InvalidEpistemicStatus, "derived-from claims are invalid, duplicated, or self-referential");
    }
    if (!record.derived_from.empty() &&
        (record.provenance.origin != ProvenanceOrigin::Derived || !nonempty(record.epistemic_rationale, 1024U)))
        return fail(MemoryError::InvalidEpistemicStatus, "derived-from lineage requires derived provenance and rationale");
    if (record.status == EpistemicStatus::Inference &&
        (record.provenance.origin != ProvenanceOrigin::Derived || record.derived_from.empty() ||
         !nonempty(record.epistemic_rationale, 1024U)))
        return fail(MemoryError::InvalidEpistemicStatus, "inference requires derivation provenance, parent claims, and rationale");
    if (record.status == EpistemicStatus::EvidenceBackedBelief &&
        (record.evidence.empty() || !nonempty(record.epistemic_rationale, 1024U)))
        return fail(MemoryError::EvidenceRequired, "evidence-backed belief requires evidence and rationale");
    if (record.status == EpistemicStatus::VerifiedKnowledge &&
        (!has_validated_evidence(record) || !nonempty(record.epistemic_rationale, 1024U)))
        return fail(MemoryError::VerificationRequired, "verified knowledge requires validated non-model evidence and rationale");
    if (record.status == EpistemicStatus::Disputed || record.status == EpistemicStatus::Retracted)
        return fail(MemoryError::InvalidEpistemicStatus, "disputed and retracted states must be reached through explicit graph transitions");
    return {};
}

bool is_temporally_valid(const MemoryRecord& record, Timestamp now) noexcept {
    if (now < record.temporal.valid_from) return false;
    return !record.temporal.valid_until || now < *record.temporal.valid_until;
}

ValidationResult MemoryGraph::add_record(MemoryRecord record) {
    const auto validation = validate_record(record);
    if (!validation) return validation;
    if (records_.size() >= kMaximumRecords) return fail(MemoryError::CapacityExceeded, "memory record capacity exceeded");
    if (records_.contains(record.id)) return fail(MemoryError::DuplicateRecord, "memory identifier already exists");
    const MemoryRecord* predecessor = nullptr;
    for (const auto& [id, existing] : records_) {
        static_cast<void>(id);
        if (existing.claim_id == record.claim_id && existing.revision >= record.revision)
            return fail(MemoryError::RevisionConflict, "claim revision is not newer than existing history");
    }
    if (record.revision == 1U) {
        if (has_claim(record.claim_id)) return fail(MemoryError::RevisionConflict, "claim already has a first revision");
    } else {
        if (!record.supersedes) return fail(MemoryError::RevisionConflict, "later revision has no predecessor");
        predecessor = find(*record.supersedes);
        if (!predecessor || predecessor->claim_id != record.claim_id ||
            predecessor->revision + 1U != record.revision ||
            predecessor->provenance.observed_at > record.provenance.observed_at)
            return fail(MemoryError::RevisionConflict, "revision predecessor does not match claim/time lineage");
    }
    if (record.status == EpistemicStatus::Disputed || record.status == EpistemicStatus::Retracted)
        return fail(MemoryError::InvalidEpistemicStatus, "new records cannot start disputed or retracted");

    std::vector<MemoryRelation> generated_relations;
    generated_relations.reserve((predecessor ? 1U : 0U) + record.derived_from.size());
    if (predecessor) {
        const auto relation_type = record.revision_relation == RevisionRelation::Corrects
            ? MemoryRelationType::Corrects : MemoryRelationType::Supersedes;
        generated_relations.push_back({record.id, predecessor->id, relation_type,
            record.revision_reason, record.provenance.observed_at});
    }
    if (record.status == EpistemicStatus::Inference || !record.derived_from.empty()) {
        for (const auto& parent_claim : record.derived_from) {
            const MemoryRecord* latest_parent = nullptr;
            for (const auto& [candidate_id, candidate] : records_) {
                static_cast<void>(candidate_id);
                if (candidate.claim_id == parent_claim &&
                    (!latest_parent || candidate.revision > latest_parent->revision)) latest_parent = &candidate;
            }
            if (!latest_parent)
                return fail(MemoryError::MissingRecord, "derived claim references a missing parent claim");
            if (latest_parent->provenance.observed_at > record.provenance.observed_at)
                return fail(MemoryError::InvalidRelation, "derived claim cannot predate its parent observation");
            generated_relations.push_back({record.id, latest_parent->id, MemoryRelationType::DerivedFrom,
                record.epistemic_rationale, record.provenance.observed_at});
        }
    }
    if (generated_relations.size() > kMaximumRelations - relations_.size())
        return fail(MemoryError::CapacityExceeded, "memory relation capacity exceeded");

    // Reserve relation storage before mutating the record map so generated lineage is atomic
    // with respect to ordinary allocation failures.
    relations_.reserve(relations_.size() + generated_relations.size());
    const auto id = record.id;
    const auto [stored, inserted] = records_.emplace(id, std::move(record));
    if (!inserted) return fail(MemoryError::DuplicateRecord, "memory identifier already exists");
    static_cast<void>(stored);
    for (auto& relation : generated_relations) relations_.push_back(std::move(relation));
    return {};
}

ValidationResult MemoryGraph::add_relation(MemoryRelation relation) {
    if (!valid_enum(relation.type) || !nonempty(relation.rationale, 1024U) || relation.created_at < 0 ||
        relation.from == relation.to)
        return fail(MemoryError::InvalidRelation, "relation metadata or endpoints are invalid");
    const auto* from = find(relation.from);
    const auto* to = find(relation.to);
    if (!from || !to) return fail(MemoryError::MissingRecord, "relation endpoint does not exist");
    if (relation.created_at < from->provenance.observed_at || relation.created_at < to->provenance.observed_at)
        return fail(MemoryError::InvalidRelation, "relation cannot predate either endpoint observation");
    if (relation.type == MemoryRelationType::Supersedes || relation.type == MemoryRelationType::Corrects)
        return fail(MemoryError::InvalidRelation, "revision relations are created only by adding a versioned record");
    if (relation.type == MemoryRelationType::DerivedFrom && !contains_claim(from->derived_from, to->claim_id))
        return fail(MemoryError::InvalidRelation, "derived-from relation is absent from the record's derivation lineage");
    if ((relation.type == MemoryRelationType::Contradicts || relation.type == MemoryRelationType::Refutes) &&
        from->claim_id == to->claim_id)
        return fail(MemoryError::InvalidRelation, "contradiction/refutation relation requires distinct claims");
    if (relations_.size() >= kMaximumRelations)
        return fail(MemoryError::CapacityExceeded, "memory relation capacity exceeded");
    if (std::find(relations_.begin(), relations_.end(), relation) != relations_.end())
        return fail(MemoryError::InvalidRelation, "duplicate memory relation");
    relations_.push_back(std::move(relation));
    return {};
}

bool MemoryGraph::has_dispute_relation(const MemoryId& id) const noexcept {
    return std::any_of(relations_.begin(), relations_.end(), [&](const MemoryRelation& relation) {
        return (relation.from == id || relation.to == id) &&
            (relation.type == MemoryRelationType::Contradicts || relation.type == MemoryRelationType::Refutes);
    });
}

ValidationResult MemoryGraph::transition(EpistemicTransition change) {
    auto found = records_.find(change.record);
    if (found == records_.end()) return fail(MemoryError::MissingRecord, "transition record does not exist");
    if (!valid_enum(change.from) || !valid_enum(change.to) || change.occurred_at < 0)
        return fail(MemoryError::InvalidTransition, "transition metadata is invalid");
    if (!nonempty(change.reason, 1024U)) {
        if (change.to == EpistemicStatus::Retracted)
            return fail(MemoryError::RetractionReasonRequired, "retraction requires an explicit reason");
        return fail(MemoryError::InvalidTransition, "epistemic transition requires a reason");
    }
    auto& record = found->second;
    if (record.status != change.from || !allowed_transition(change.from, change.to) ||
        change.occurred_at < record.provenance.observed_at)
        return fail(MemoryError::InvalidTransition, "epistemic transition is not allowed from the current state or predates the record");
    if (change.to == EpistemicStatus::EvidenceBackedBelief && record.evidence.empty())
        return fail(MemoryError::EvidenceRequired, "evidence-backed belief requires evidence references");
    if (change.to == EpistemicStatus::Inference &&
        (record.provenance.origin != ProvenanceOrigin::Derived || record.derived_from.empty()))
        return fail(MemoryError::InvalidEpistemicStatus, "inference requires derivation lineage");
    if (change.to == EpistemicStatus::Inference) {
        for (const auto& parent_claim : record.derived_from) {
            if (!has_claim(parent_claim))
                return fail(MemoryError::MissingRecord, "inference parent claim is missing");
        }
    }
    if (change.to == EpistemicStatus::Assumption && !nonempty(change.reason, 1024U))
        return fail(MemoryError::InvalidEpistemicStatus, "assumption requires rationale");
    if (change.to == EpistemicStatus::VerifiedKnowledge && !has_validated_evidence(record))
        return fail(MemoryError::VerificationRequired, "verified knowledge requires validated non-model evidence");
    if (change.to == EpistemicStatus::VerifiedKnowledge) {
        const auto latest_verification = std::max_element(record.evidence_verifications.begin(),
            record.evidence_verifications.end(), [](const auto& left, const auto& right) {
                return left.verified_at() < right.verified_at();
            });
        if (latest_verification != record.evidence_verifications.end() &&
            change.occurred_at < latest_verification->verified_at())
            return fail(MemoryError::InvalidTransition, "verified transition predates evidence validation");
    }
    if (change.to == EpistemicStatus::Disputed && !has_dispute_relation(record.id))
        return fail(MemoryError::RelationRequired, "disputed state requires a contradiction or refutation relation");
    if (change.to == EpistemicStatus::Retracted && !nonempty(change.reason, 1024U))
        return fail(MemoryError::RetractionReasonRequired, "retraction requires an explicit reason");
    if (transitions_.size() >= kMaximumTransitions)
        return fail(MemoryError::CapacityExceeded, "epistemic transition capacity exceeded");
    const auto target_status = change.to;
    std::string new_rationale = change.reason;
    std::string new_retraction_reason;
    if (target_status == EpistemicStatus::Retracted) new_retraction_reason = change.reason;
    transitions_.reserve(transitions_.size() + 1U);
    transitions_.push_back(std::move(change));
    record.status = target_status;
    record.epistemic_rationale.swap(new_rationale);
    if (target_status == EpistemicStatus::Retracted) record.retraction_reason.swap(new_retraction_reason);
    return {};
}

const MemoryRecord* MemoryGraph::find(const MemoryId& id) const noexcept {
    const auto found = records_.find(id);
    return found == records_.end() ? nullptr : &found->second;
}

std::vector<MemoryRecord> MemoryGraph::records_for_claim(const ClaimId& claim) const {
    std::vector<MemoryRecord> result;
    for (const auto& [id, record] : records_) {
        static_cast<void>(id);
        if (record.claim_id == claim) result.push_back(record);
    }
    std::sort(result.begin(), result.end(), [](const MemoryRecord& left, const MemoryRecord& right) {
        return left.revision < right.revision;
    });
    return result;
}

bool MemoryGraph::has_claim(const ClaimId& id) const noexcept {
    return std::any_of(records_.begin(), records_.end(), [&](const auto& item) {
        return item.second.claim_id == id;
    });
}

const char* to_string(MemoryError error) noexcept {
    switch (error) {
    case MemoryError::None: return "none";
    case MemoryError::InvalidIdentifier: return "invalid_identifier";
    case MemoryError::InvalidContent: return "invalid_content";
    case MemoryError::InvalidProvenance: return "invalid_provenance";
    case MemoryError::InvalidEvidence: return "invalid_evidence";
    case MemoryError::InvalidEpistemicStatus: return "invalid_epistemic_status";
    case MemoryError::InvalidConfidence: return "invalid_confidence";
    case MemoryError::InvalidTemporalValidity: return "invalid_temporal_validity";
    case MemoryError::InvalidRetention: return "invalid_retention";
    case MemoryError::InvalidSensitivity: return "invalid_sensitivity";
    case MemoryError::DuplicateRecord: return "duplicate_record";
    case MemoryError::MissingRecord: return "missing_record";
    case MemoryError::RevisionConflict: return "revision_conflict";
    case MemoryError::InvalidRelation: return "invalid_relation";
    case MemoryError::InvalidTransition: return "invalid_transition";
    case MemoryError::EvidenceRequired: return "evidence_required";
    case MemoryError::VerificationRequired: return "verification_required";
    case MemoryError::RelationRequired: return "relation_required";
    case MemoryError::RetractionReasonRequired: return "retraction_reason_required";
    case MemoryError::CapacityExceeded: return "capacity_exceeded";
    }
    return "unknown";
}

} // namespace sovereign::memory
