#pragma once

#include "cognitive_types.hpp"
#include "secure_random.hpp"

#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace sovereign::cognitive
{

enum class ProposalStatus : std::uint8_t
{
    Proposed = 0,
    Accepted = 1,
    Rejected = 2,
    Expired = 3
};

struct Proposal
{
    AnalysisId id{};
    PrincipalId owner{};
    std::string summary;
    std::string evidence_hash;
    std::string evidence_gate{"explicit_governance"};
    std::uint64_t created_unix_seconds{0};
    ProposalStatus status{ProposalStatus::Proposed};
    bool approved{false};
};

struct QuietHours
{
    std::uint8_t start_hour{3};
    std::uint8_t start_minute{0};
    std::uint8_t end_hour{5};
    std::uint8_t end_minute{0};
};

struct InitiativeLimits
{
    std::uint32_t hourly_limit{15};
    QuietHours quiet_hours{};
};

enum class InitiativeError : std::uint8_t
{
    Ok = 0,
    InvalidArgument,
    QuietHours,
    RateLimited,
    StorageFailure,
    EntropyUnavailable
};

struct InitiativeResult
{
    InitiativeError error{InitiativeError::Ok};
    Proposal value{};

    [[nodiscard]] bool Ok() const noexcept
    {
        return error == InitiativeError::Ok;
    }
};

class InitiativeManager
{
public:
    explicit InitiativeManager(common::SecureRandomBytesProvider provider = nullptr);
    [[nodiscard]] bool Open(const std::filesystem::path& directory);
    [[nodiscard]] bool Close();
    [[nodiscard]] bool Save() const;
    [[nodiscard]] bool Configure(const InitiativeLimits& limits);
    [[nodiscard]] InitiativeResult SubmitProposal(
        const PrincipalId& owner,
        const std::string& summary,
        const std::string& evidence_hash,
        std::uint64_t now_unix_seconds = 0);
    [[nodiscard]] bool MarkProposal(
        const AnalysisId& id,
        ProposalStatus status);
    [[nodiscard]] std::vector<Proposal> List() const;

private:
    static std::uint64_t Now();
    Result<AnalysisId> NewId() const;
    static bool IsQuiet(const QuietHours& hours, std::uint64_t now_unix_seconds);
    static bool IsValid(const InitiativeLimits& limits) noexcept;
    bool SaveLocked() const;

    mutable std::mutex mutex_;
    InitiativeLimits limits_{};
    std::deque<std::uint64_t> accepted_at_;
    std::vector<Proposal> proposals_;
    std::filesystem::path proposal_file_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
};

} // namespace sovereign::cognitive
