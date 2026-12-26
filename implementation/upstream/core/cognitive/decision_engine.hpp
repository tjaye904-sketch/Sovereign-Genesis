#pragma once

#include "cognitive_types.hpp"
#include "governance_service.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace sovereign::cognitive
{

class DecisionEngine
{
public:
    explicit DecisionEngine(
        sovereign::governance::GovernanceService* governance = nullptr,
        common::SecureRandomBytesProvider provider = nullptr);

    Result<void> Open(const std::filesystem::path& directory);
    Result<void> Close();
    Result<void> Save() const;
    Result<void> Load();

    Result<DecisionRecommendation> RecommendAction(
        const PrincipalId& requester,
        const std::string& action,
        const std::string& summary,
        const std::string& evidence_ref);

    Result<void> RecordOutcome(
        const std::string& action,
        const std::string& context,
        bool success,
        const std::string& evidence_ref);

    Result<DecisionProbability> Estimate(
        const std::string& action,
        const std::string& context) const;

    Result<void> AssertApproved(
        const std::array<std::uint8_t, 16>& governance_decision_id) const;

private:
    struct Outcome
    {
        std::string action;
        std::string context;
        bool success{false};
        std::string evidence_ref;
    };

    Result<AnalysisId> NewId() const;
    static std::uint64_t NowUnixSeconds();
    bool SaveLocked() const;
    bool LoadLocked();

    sovereign::governance::GovernanceService* governance_;
    mutable std::mutex outcomes_mutex_;
    std::vector<Outcome> outcomes_;
    std::filesystem::path directory_;
    bool open_{false};
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
};

} // namespace sovereign::cognitive
