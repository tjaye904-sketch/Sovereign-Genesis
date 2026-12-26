#include "decision_engine.hpp"

#include <array>
#include <chrono>
#include <fstream>
#include <utility>

namespace sovereign::cognitive
{
namespace
{
constexpr char kOutcomesFileName[] = "decision_outcomes.dat";
constexpr char kOutcomesFileHeader[] = "SOVEREIGN_DECISION_OUTCOMES_V1";
constexpr std::size_t kMaxEvidenceRefs = 32;

std::string HexEncode(const std::string& value)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string encoded;
    encoded.reserve(value.size() * 2);
    for (const unsigned char byte : value)
    {
        encoded.push_back(kHex[byte >> 4]);
        encoded.push_back(kHex[byte & 0x0F]);
    }
    return encoded;
}

bool HexDecode(const std::string& encoded, std::string& value)
{
    if (encoded.size() % 2 != 0)
        return false;

    auto nibble = [](char ch) -> int {
        if (ch >= '0' && ch <= '9')
            return ch - '0';
        if (ch >= 'a' && ch <= 'f')
            return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F')
            return ch - 'A' + 10;
        return -1;
    };

    value.clear();
    value.reserve(encoded.size() / 2);
    for (std::size_t i = 0; i < encoded.size(); i += 2)
    {
        const int hi = nibble(encoded[i]);
        const int lo = nibble(encoded[i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        value.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

bool SplitOutcomeFields(const std::string& line, std::array<std::string, 4>& fields)
{
    std::size_t start = 0;
    for (std::size_t index = 0; index < fields.size(); ++index)
    {
        const auto separator = line.find('|', start);
        if (index + 1 == fields.size())
        {
            if (separator != std::string::npos)
                return false;
            fields[index] = line.substr(start);
            return true;
        }
        if (separator == std::string::npos)
            return false;
        fields[index] = line.substr(start, separator - start);
        start = separator + 1;
    }
    return false;
}
} // namespace

Result<AnalysisId> DecisionEngine::NewId() const
{
    return GenerateAnalysisId(random_bytes_provider_);
}

std::uint64_t DecisionEngine::NowUnixSeconds()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

DecisionEngine::DecisionEngine(
    sovereign::governance::GovernanceService* governance,
    common::SecureRandomBytesProvider provider)
    : governance_(governance)
    , random_bytes_provider_(provider)
{
}

Result<void> DecisionEngine::Open(const std::filesystem::path& directory)
{
    Result<void> result;
    if (directory.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(outcomes_mutex_);
    if (open_ && !SaveLocked())
    {
        result.error = CognitiveError::StorageFailure;
        return result;
    }

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
    {
        result.error = CognitiveError::StorageFailure;
        return result;
    }

    const auto previous_directory = directory_;
    const auto previous_open = open_;
    auto previous_outcomes = outcomes_;
    directory_ = directory;
    open_ = true;

    const auto file = directory_ / kOutcomesFileName;
    const bool file_exists = std::filesystem::exists(file, ec);
    if (ec || !LoadLocked() || (!file_exists && !SaveLocked()))
    {
        directory_ = previous_directory;
        open_ = previous_open;
        outcomes_ = std::move(previous_outcomes);
        result.error = CognitiveError::StorageFailure;
    }
    return result;
}

Result<void> DecisionEngine::Close()
{
    Result<void> result;
    std::lock_guard lock(outcomes_mutex_);
    if (open_ && !SaveLocked())
    {
        result.error = CognitiveError::StorageFailure;
        return result;
    }
    open_ = false;
    directory_.clear();
    return result;
}

Result<void> DecisionEngine::Save() const
{
    Result<void> result;
    std::lock_guard lock(outcomes_mutex_);
    if (!open_ || !SaveLocked())
        result.error = CognitiveError::StorageFailure;
    return result;
}

Result<void> DecisionEngine::Load()
{
    Result<void> result;
    std::lock_guard lock(outcomes_mutex_);
    if (!open_ || !LoadLocked())
        result.error = CognitiveError::StorageFailure;
    return result;
}

Result<DecisionRecommendation> DecisionEngine::RecommendAction(
    const PrincipalId& requester,
    const std::string& action,
    const std::string& summary,
    const std::string& evidence_ref)
{
    Result<DecisionRecommendation> result;
    if (action.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }
    if (governance_ == nullptr)
    {
        result.error = CognitiveError::GovernanceRequired;
        return result;
    }

    sovereign::governance::PrincipalId gov_requester{};
    gov_requester.bytes = requester.bytes;

    auto generated_id = NewId();
    if (!generated_id.Ok())
    {
        result.error = generated_id.error;
        return result;
    }

    const auto decision = governance_->RequestDecision(
        gov_requester,
        action,
        summary,
        evidence_ref);
    if (!decision.Ok())
    {
        result.error = CognitiveError::StorageFailure;
        return result;
    }

    DecisionRecommendation rec;
    rec.id = generated_id.value;
    rec.requester = requester;
    rec.action = action;
    rec.summary = summary;
    rec.evidence_ref = evidence_ref;
    rec.governance_decision_id = decision.value.bytes;
    rec.submitted_to_governance = true;
    rec.created_unix_seconds = NowUnixSeconds();
    result.value = rec;
    return result;
}

Result<void> DecisionEngine::RecordOutcome(
    const std::string& action,
    const std::string& context,
    bool success,
    const std::string& evidence_ref)
{
    Result<void> result;
    if (action.empty() || context.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(outcomes_mutex_);
    outcomes_.push_back({action, context, success, evidence_ref});
    if (open_ && !SaveLocked())
    {
        outcomes_.pop_back();
        result.error = CognitiveError::StorageFailure;
    }
    return result;
}

Result<DecisionProbability> DecisionEngine::Estimate(
    const std::string& action,
    const std::string& context) const
{
    Result<DecisionProbability> result;
    if (action.empty() || context.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    result.value.action = action;
    result.value.context = context;
    {
        std::lock_guard lock(outcomes_mutex_);
        for (const auto& outcome : outcomes_)
        {
            if (outcome.action != action || outcome.context != context)
            {
                continue;
            }
            if (outcome.success)
            {
                ++result.value.successes;
            }
            else
            {
                ++result.value.failures;
            }
            if (!outcome.evidence_ref.empty())
            {
                if (result.value.evidence_refs.size() == kMaxEvidenceRefs)
                    result.value.evidence_refs.erase(result.value.evidence_refs.begin());
                result.value.evidence_refs.push_back(outcome.evidence_ref);
            }
        }
    }

    const auto sample_count = result.value.successes + result.value.failures;
    result.value.probability =
        static_cast<double>(result.value.successes + 1) /
        static_cast<double>(sample_count + 2);
    result.value.confidence =
        static_cast<double>(sample_count) / static_cast<double>(sample_count + 2);
    result.value.uncertainty = 1.0 - result.value.confidence;
    return result;
}

bool DecisionEngine::LoadLocked()
{
    std::ifstream input(directory_ / kOutcomesFileName, std::ios::binary);
    if (!input)
    {
        std::error_code ec;
        const bool exists = std::filesystem::exists(directory_ / kOutcomesFileName, ec);
        if (ec || exists)
            return false;
        outcomes_.clear();
        return true;
    }

    std::string line;
    if (!std::getline(input, line))
        return false;
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    if (line != kOutcomesFileHeader)
        return false;

    std::vector<Outcome> loaded;
    while (std::getline(input, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;

        std::array<std::string, 4> fields;
        Outcome outcome;
        if (!SplitOutcomeFields(line, fields) ||
            (fields[0] != "0" && fields[0] != "1") ||
            !HexDecode(fields[1], outcome.action) ||
            !HexDecode(fields[2], outcome.context) ||
            !HexDecode(fields[3], outcome.evidence_ref) ||
            outcome.action.empty() || outcome.context.empty())
        {
            return false;
        }
        outcome.success = fields[0] == "1";
        loaded.push_back(std::move(outcome));
    }
    if (input.bad())
        return false;

    outcomes_ = std::move(loaded);
    return true;
}

bool DecisionEngine::SaveLocked() const
{
    std::ofstream output(directory_ / kOutcomesFileName, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;

    output << kOutcomesFileHeader << '\n';
    for (const auto& outcome : outcomes_)
    {
        output << (outcome.success ? 1 : 0) << '|'
               << HexEncode(outcome.action) << '|'
               << HexEncode(outcome.context) << '|'
               << HexEncode(outcome.evidence_ref) << '\n';
    }
    output.flush();
    if (!output)
        return false;
    output.close();
    return !output.fail();
}

Result<void> DecisionEngine::AssertApproved(
    const std::array<std::uint8_t, 16>& governance_decision_id) const
{
    Result<void> result;
    if (governance_ == nullptr)
    {
        result.error = CognitiveError::GovernanceRequired;
        return result;
    }

    sovereign::governance::DecisionId id{};
    id.bytes = governance_decision_id;
    auto got = governance_->Get(id);
    if (!got.Ok())
    {
        result.error = CognitiveError::GovernanceRequired;
        return result;
    }
    if (got.value.status != sovereign::governance::DecisionStatus::Approved)
    {
        result.error = CognitiveError::NotApproved;
        return result;
    }
    return result;
}

} // namespace sovereign::cognitive
