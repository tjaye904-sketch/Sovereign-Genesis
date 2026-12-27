#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <utility>

namespace sovereign::memory {

namespace testing { class EvidenceVerifierFixture; }

using Timestamp = std::int64_t; // Unix milliseconds; injected for deterministic domain validation.

struct MemoryId { std::string value; friend bool operator==(const MemoryId&, const MemoryId&) = default; };
struct ClaimId { std::string value; friend bool operator==(const ClaimId&, const ClaimId&) = default; };
struct EvidenceId { std::string value; friend bool operator==(const EvidenceId&, const EvidenceId&) = default; };

struct MemoryIdLess {
    bool operator()(const MemoryId& left, const MemoryId& right) const noexcept {
        return left.value < right.value;
    }
};

enum class MemoryKind : std::uint8_t { Working = 1, Episodic, Semantic, Procedural, Project };
enum class ProvenanceOrigin : std::uint8_t { OwnerProvided = 1, SystemObserved, ExternalSource, ModelGenerated, Derived, Imported };
enum class SourceTrust : std::uint8_t { Unverified = 1, OwnerAsserted, SourceValidated, Corroborated };
enum class EvidenceValidation : std::uint8_t { Unvalidated = 1, Validated, Corroborated };
enum class EpistemicStatus : std::uint8_t { Unknown = 1, Assumption, Inference, EvidenceBackedBelief, VerifiedKnowledge, Disputed, Retracted };
enum class ConfidenceBasis : std::uint8_t { UncalibratedEstimate = 1, EmpiricallyCalibrated };
enum class SensitivityClass : std::uint8_t { Public = 1, Internal, Personal, Sensitive, Restricted };
enum class RetentionClass : std::uint8_t { DoNotPersist = 1, Ephemeral, Session, Durable, OwnerControlled };
enum class RevisionRelation : std::uint8_t { Initial = 1, Supersedes, Corrects };
enum class MemoryRelationType : std::uint8_t { Supports = 1, Refutes, Contradicts, DerivedFrom, Supersedes, Corrects };

struct EvidenceRef {
    EvidenceId id;
    ProvenanceOrigin origin{ProvenanceOrigin::ExternalSource};
    std::string source_id;
    std::string locator;
    Timestamp captured_at{0};
    friend bool operator==(const EvidenceRef&, const EvidenceRef&) = default;
};

// Opaque evidence-validation result. Production construction requires a future trusted verifier;
// LEAP-003 exposes only a test fixture, never a public validation constructor.
class EvidenceVerification final {
public:
    EvidenceVerification(const EvidenceVerification&) = default;
    EvidenceVerification(EvidenceVerification&&) noexcept = default;
    EvidenceVerification& operator=(const EvidenceVerification&) = default;
    EvidenceVerification& operator=(EvidenceVerification&&) noexcept = default;
    [[nodiscard]] const EvidenceId& evidence_id() const noexcept { return evidence_.id; }
    [[nodiscard]] const EvidenceRef& evidence() const noexcept { return evidence_; }
    [[nodiscard]] EvidenceValidation validation() const noexcept { return validation_; }
    [[nodiscard]] const std::string& method() const noexcept { return method_; }
    [[nodiscard]] Timestamp verified_at() const noexcept { return verified_at_; }
private:
    EvidenceVerification() = default;
    EvidenceVerification(EvidenceRef evidence, EvidenceValidation validation, std::string method, Timestamp verified_at)
        : evidence_(std::move(evidence)), validation_(validation), method_(std::move(method)), verified_at_(verified_at) {}
    EvidenceRef evidence_;
    EvidenceValidation validation_{EvidenceValidation::Unvalidated};
    std::string method_;
    Timestamp verified_at_{0};
    friend class testing::EvidenceVerifierFixture;
};

struct Provenance {
    ProvenanceOrigin origin{ProvenanceOrigin::OwnerProvided};
    std::string source_id;
    Timestamp captured_at{0};
    Timestamp observed_at{0};
    SourceTrust source_trust{SourceTrust::Unverified};
    std::string trust_method;
    std::string method;
    std::vector<std::string> transformations;
};

struct ConfidenceEstimate {
    std::uint16_t basis_points{0}; // 0..10,000; optional on MemoryRecord.
    ConfidenceBasis basis{ConfidenceBasis::UncalibratedEstimate};
    std::string method;
    std::string calibration_reference;
    std::uint32_t sample_count{0};
};

struct TemporalValidity {
    Timestamp observed_at{0};
    Timestamp valid_from{0};
    std::optional<Timestamp> valid_until;
};

struct RetentionDirective {
    RetentionClass retention{RetentionClass::DoNotPersist};
    std::optional<Timestamp> expires_at;
    std::string owner_deletion_policy;
};

struct MemoryRecord {
    MemoryId id;
    ClaimId claim_id;
    MemoryKind kind{MemoryKind::Working};
    std::string content;
    EpistemicStatus status{EpistemicStatus::Unknown};
    Provenance provenance;
    std::vector<EvidenceRef> evidence;
    std::vector<EvidenceVerification> evidence_verifications;
    std::optional<ConfidenceEstimate> confidence;
    TemporalValidity temporal;
    SensitivityClass sensitivity{SensitivityClass::Internal};
    RetentionDirective retention;
    std::uint32_t revision{1};
    RevisionRelation revision_relation{RevisionRelation::Initial};
    std::optional<MemoryId> supersedes;
    std::string revision_reason;
    std::vector<ClaimId> derived_from;
    std::string epistemic_rationale;
    std::string retraction_reason;
};

struct MemoryRelation {
    MemoryId from;
    MemoryId to;
    MemoryRelationType type{MemoryRelationType::Supports};
    std::string rationale;
    Timestamp created_at{0};
    friend bool operator==(const MemoryRelation&, const MemoryRelation&) = default;
};

struct EpistemicTransition {
    MemoryId record;
    EpistemicStatus from{EpistemicStatus::Unknown};
    EpistemicStatus to{EpistemicStatus::Unknown};
    std::string reason;
    Timestamp occurred_at{0};
};

enum class MemoryError : std::uint8_t {
    None = 0,
    InvalidIdentifier,
    InvalidContent,
    InvalidProvenance,
    InvalidEvidence,
    InvalidEpistemicStatus,
    InvalidConfidence,
    InvalidTemporalValidity,
    InvalidRetention,
    InvalidSensitivity,
    DuplicateRecord,
    MissingRecord,
    RevisionConflict,
    InvalidRelation,
    InvalidTransition,
    EvidenceRequired,
    VerificationRequired,
    RelationRequired,
    RetractionReasonRequired,
    CapacityExceeded
};

struct ValidationResult {
    MemoryError error{MemoryError::None};
    std::string message;
    [[nodiscard]] bool ok() const noexcept { return error == MemoryError::None; }
    explicit operator bool() const noexcept { return ok(); }
};

[[nodiscard]] ValidationResult validate_record(const MemoryRecord& record);
[[nodiscard]] bool is_temporally_valid(const MemoryRecord& record, Timestamp now) noexcept;
[[nodiscard]] const char* to_string(MemoryError error) noexcept;

class MemoryGraph final {
public:
    [[nodiscard]] ValidationResult add_record(MemoryRecord record);
    [[nodiscard]] ValidationResult add_relation(MemoryRelation relation);
    [[nodiscard]] ValidationResult transition(EpistemicTransition transition);
    [[nodiscard]] const MemoryRecord* find(const MemoryId& id) const noexcept;
    [[nodiscard]] std::vector<MemoryRecord> records_for_claim(const ClaimId& claim) const;
    [[nodiscard]] const std::vector<MemoryRelation>& relations() const noexcept { return relations_; }
    [[nodiscard]] const std::vector<EpistemicTransition>& transitions() const noexcept { return transitions_; }
    [[nodiscard]] std::size_t size() const noexcept { return records_.size(); }

private:
    [[nodiscard]] bool has_dispute_relation(const MemoryId& id) const noexcept;
    [[nodiscard]] bool has_claim(const ClaimId& id) const noexcept;

    std::map<MemoryId, MemoryRecord, MemoryIdLess> records_;
    std::vector<MemoryRelation> relations_;
    std::vector<EpistemicTransition> transitions_;
};

} // namespace sovereign::memory
