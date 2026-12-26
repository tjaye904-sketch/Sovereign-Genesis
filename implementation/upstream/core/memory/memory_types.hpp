#pragma once

#include "principal_id.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sovereign::memory
{

using ::sovereign::PrincipalId;

struct RecordId
{
    std::array<std::uint8_t, 16> bytes{};
};

inline bool operator==(const RecordId& a, const RecordId& b) noexcept
{
    return a.bytes == b.bytes;
}

enum class RetentionClass : std::uint8_t
{
    Unspecified = 0,
    Ephemeral,
    Session,
    Durable,
    FreeFormHarvest,
    AdversarialSealed
};

enum class MemoryConsentState : std::uint8_t
{
    NotGranted = 0,
    Granted,
    Revoked
};

enum class MemoryDeletionState : std::uint8_t
{
    Active = 0,
    DeletePending,
    Deleted
};

struct MemoryMetadata
{
    std::string provenance;
    std::string owner;
    std::string workspace;
    std::string source_type;
    std::optional<double> confidence;
    RetentionClass retention_class{RetentionClass::Unspecified};
    std::string consent_basis;
    std::string access_scope;
    std::string deletion_behavior;
    MemoryConsentState consent_state{MemoryConsentState::NotGranted};
    MemoryDeletionState deletion_state{MemoryDeletionState::Active};
};

enum class MemoryRetentionDecision : std::uint8_t
{
    Allowed = 0,
    ConsentRequired,
    RetentionDenied
};

inline MemoryRetentionDecision ValidateMemoryRetention(
    const MemoryMetadata& metadata) noexcept
{
    if (metadata.deletion_state == MemoryDeletionState::Deleted ||
        metadata.deletion_state == MemoryDeletionState::DeletePending)
        return MemoryRetentionDecision::RetentionDenied;

    if ((metadata.retention_class == RetentionClass::FreeFormHarvest ||
         metadata.retention_class == RetentionClass::AdversarialSealed) &&
        metadata.consent_state != MemoryConsentState::Granted)
        return MemoryRetentionDecision::ConsentRequired;

    return MemoryRetentionDecision::Allowed;
}

struct MemoryRecord
{
    RecordId id{};
    PrincipalId author{};
    std::uint64_t created_unix_seconds{0};
    std::vector<std::string> tags;
    std::string body;
    // Phase V
    double importance{0.5}; // 0..1
    std::uint64_t last_access_unix_seconds{0};
    std::uint32_t access_count{0};
    // created_unix_seconds is the record's provenance timestamp.
    MemoryMetadata metadata{};
};

struct ScoredRecord
{
    MemoryRecord record;
    double score{0}; // aged importance
};

enum class MemoryError : std::uint8_t
{
    Ok = 0,
    NotFound,
    InvalidArgument,
    ConsentRequired,
    RetentionDenied,
    StorageFailure,
    EntropyUnavailable
};

template <typename T>
struct Result
{
    MemoryError error{MemoryError::Ok};
    T value{};
    [[nodiscard]] bool Ok() const noexcept
    {
        return error == MemoryError::Ok;
    }
};

template <>
struct Result<void>
{
    MemoryError error{MemoryError::Ok};
    [[nodiscard]] bool Ok() const noexcept
    {
        return error == MemoryError::Ok;
    }
};

} // namespace sovereign::memory
