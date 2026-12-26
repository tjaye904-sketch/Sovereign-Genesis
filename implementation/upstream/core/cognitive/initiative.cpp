#include "initiative.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <sstream>

namespace sovereign::cognitive
{
namespace
{
constexpr std::uint64_t kRateWindowSeconds = 60 * 60;
constexpr char kProposalFileHeaderV1[] = "SOVEREIGN_INITIATIVES_V1";
constexpr char kProposalFileHeader[] = "SOVEREIGN_INITIATIVES_V2";
constexpr char kGovernanceEvidenceGate[] = "explicit_governance";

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
    {
        return false;
    }

    auto nibble = [](char ch) -> int {
        if (ch >= '0' && ch <= '9')
        {
            return ch - '0';
        }
        if (ch >= 'a' && ch <= 'f')
        {
            return ch - 'a' + 10;
        }
        if (ch >= 'A' && ch <= 'F')
        {
            return ch - 'A' + 10;
        }
        return -1;
    };

    value.clear();
    value.reserve(encoded.size() / 2);
    for (std::size_t i = 0; i < encoded.size(); i += 2)
    {
        const int hi = nibble(encoded[i]);
        const int lo = nibble(encoded[i + 1]);
        if (hi < 0 || lo < 0)
        {
            return false;
        }
        value.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

bool ReadProposals(
    const std::filesystem::path& file,
    std::vector<Proposal>& proposals)
{
    std::ifstream input(file, std::ios::binary);
    if (!input)
    {
        return false;
    }

    std::string line;
    if (!std::getline(input, line) ||
        (line != kProposalFileHeaderV1 && line != kProposalFileHeader))
    {
        return false;
    }
    const bool legacy_format = line == kProposalFileHeaderV1;

    std::vector<Proposal> loaded;
    while (std::getline(input, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        if (line.empty())
        {
            continue;
        }

        std::istringstream fields(line);
        std::string id_hex;
        std::string owner_hex;
        std::string created_text;
        std::string status_text;
        std::string summary_hex;
        std::string evidence_hash_hex;
        std::string evidence_gate_hex;
        std::string approved_text;
        std::string extra;
        if (!std::getline(fields, id_hex, '|') ||
            !std::getline(fields, owner_hex, '|') ||
            !std::getline(fields, created_text, '|') ||
            !std::getline(fields, status_text, '|') ||
            !std::getline(fields, summary_hex, '|'))
        {
            return false;
        }
        bool approved = false;
        if (!legacy_format)
        {
            if (!std::getline(fields, evidence_hash_hex, '|') ||
                !std::getline(fields, evidence_gate_hex, '|') ||
                !std::getline(fields, approved_text, '|') ||
                (approved_text != "0" && approved_text != "1") ||
                std::getline(fields, extra))
            {
                return false;
            }
            approved = approved_text == "1";
        }
        else if (std::getline(fields, extra))
        {
            return false;
        }

        Proposal proposal;
        std::uint64_t created = 0;
        unsigned long status = 0;
        try
        {
            std::size_t parsed = 0;
            created = std::stoull(created_text, &parsed);
            if (parsed != created_text.size())
            {
                return false;
            }
            status = std::stoul(status_text, &parsed);
            if (parsed != status_text.size() ||
                status > static_cast<unsigned long>(ProposalStatus::Expired))
            {
                return false;
            }
        }
        catch (...)
        {
            return false;
        }

        if (!sovereign::FromHex(id_hex, proposal.id.bytes) ||
            !sovereign::FromHex(owner_hex, proposal.owner.bytes) ||
            sovereign::IsNil(proposal.owner) ||
            !HexDecode(summary_hex, proposal.summary) ||
            proposal.summary.empty() ||
            (!legacy_format &&
             (!HexDecode(evidence_hash_hex, proposal.evidence_hash) ||
              !HexDecode(evidence_gate_hex, proposal.evidence_gate))))
        {
            return false;
        }
        for (const auto& existing : loaded)
        {
            if (existing.id.bytes == proposal.id.bytes)
            {
                return false;
            }
        }

        proposal.created_unix_seconds = created;
        proposal.status = static_cast<ProposalStatus>(status);
        if (legacy_format)
        {
            proposal.evidence_gate = kGovernanceEvidenceGate;
            if (proposal.status == ProposalStatus::Accepted)
            {
                proposal.status = ProposalStatus::Proposed;
            }
        }
        else
        {
            if (approved != (proposal.status == ProposalStatus::Accepted) ||
                (approved && proposal.evidence_hash.empty()))
            {
                return false;
            }
            proposal.approved = approved;
        }
        loaded.push_back(std::move(proposal));
    }
    if (input.bad())
    {
        return false;
    }

    proposals = std::move(loaded);
    return true;
}

std::string Trim(const std::string& value)
{
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char ch) {
        return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
    });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) {
        return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
    }).base();
    if (first >= last)
    {
        return {};
    }
    return std::string(first, last);
}
} // namespace

bool InitiativeManager::Open(const std::filesystem::path& directory)
{
    if (directory.empty())
    {
        return false;
    }

    std::lock_guard lock(mutex_);
    if (!proposal_file_.empty() && !SaveLocked())
    {
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
    {
        return false;
    }

    const auto file = directory / "initiatives.db";
    const bool file_exists = std::filesystem::exists(file, ec);
    if (ec)
    {
        return false;
    }
    std::vector<Proposal> loaded;
    if (file_exists)
    {
        if (!ReadProposals(file, loaded))
        {
            return false;
        }
    }

    const auto previous_file = proposal_file_;
    const auto previous_proposals = proposals_;
    const auto previous_accepted_at = accepted_at_;
    proposal_file_ = file;
    proposals_ = std::move(loaded);
    accepted_at_.clear();
    for (const auto& proposal : proposals_)
    {
        accepted_at_.push_back(proposal.created_unix_seconds);
    }
    std::sort(accepted_at_.begin(), accepted_at_.end());

    if (!file_exists && !SaveLocked())
    {
        proposal_file_ = previous_file;
        proposals_ = previous_proposals;
        accepted_at_ = previous_accepted_at;
        return false;
    }
    return true;
}

bool InitiativeManager::Close()
{
    std::lock_guard lock(mutex_);
    if (!SaveLocked())
    {
        return false;
    }
    proposal_file_.clear();
    return true;
}

bool InitiativeManager::Save() const
{
    std::lock_guard lock(mutex_);
    return SaveLocked();
}

bool InitiativeManager::SaveLocked() const
{
    if (proposal_file_.empty())
    {
        return true;
    }

    const auto temporary_file = proposal_file_.string() + ".tmp";
    bool written = false;
    {
        std::ofstream output(temporary_file, std::ios::binary | std::ios::trunc);
        if (!output)
        {
            return false;
        }

        output << kProposalFileHeader << '\n';
        for (const auto& proposal : proposals_)
        {
            output << sovereign::ToHex(proposal.id.bytes) << '|'
                   << sovereign::ToHex(proposal.owner.bytes) << '|'
                   << proposal.created_unix_seconds << '|'
                   << static_cast<unsigned int>(proposal.status) << '|'
                   << HexEncode(proposal.summary) << '|'
                   << HexEncode(proposal.evidence_hash) << '|'
                   << HexEncode(proposal.evidence_gate) << '|'
                   << (proposal.approved ? '1' : '0') << '\n';
        }
        output.flush();
        written = static_cast<bool>(output);
        output.close();
        written = written && static_cast<bool>(output);
    }
    if (!written)
    {
        std::error_code ec;
        std::filesystem::remove(temporary_file, ec);
        return false;
    }

    std::error_code ec;
    std::filesystem::rename(temporary_file, proposal_file_, ec);
    if (ec)
    {
        std::filesystem::remove(temporary_file);
        return false;
    }
    return true;
}

std::uint64_t InitiativeManager::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

InitiativeManager::InitiativeManager(common::SecureRandomBytesProvider provider)
    : random_bytes_provider_(provider)
{
}

Result<AnalysisId> InitiativeManager::NewId() const
{
    Result<AnalysisId> result;
    if (!common::FillSecureRandomBytes(result.value.bytes, random_bytes_provider_))
        result.error = CognitiveError::EntropyUnavailable;
    return result;
}

bool InitiativeManager::IsValid(const InitiativeLimits& limits) noexcept
{
    const auto& hours = limits.quiet_hours;
    if (hours.start_hour > 23 || hours.end_hour > 23 ||
        hours.start_minute > 59 || hours.end_minute > 59)
    {
        return false;
    }

    return hours.start_hour != hours.end_hour ||
           hours.start_minute != hours.end_minute;
}

bool InitiativeManager::Configure(const InitiativeLimits& limits)
{
    if (!IsValid(limits))
    {
        return false;
    }

    std::lock_guard lock(mutex_);
    limits_ = limits;
    return true;
}

bool InitiativeManager::IsQuiet(
    const QuietHours& hours,
    std::uint64_t now_unix_seconds)
{
    const auto timestamp = static_cast<std::time_t>(now_unix_seconds);
    std::tm local_time{};
    if (localtime_r(&timestamp, &local_time) == nullptr)
    {
        return true;
    }

    const unsigned int current_minute =
        static_cast<unsigned int>(local_time.tm_hour * 60 + local_time.tm_min);
    const unsigned int start_minute =
        static_cast<unsigned int>(hours.start_hour * 60 + hours.start_minute);
    const unsigned int end_minute =
        static_cast<unsigned int>(hours.end_hour * 60 + hours.end_minute);
    if (start_minute < end_minute)
    {
        return current_minute >= start_minute && current_minute < end_minute;
    }
    return current_minute >= start_minute || current_minute < end_minute;
}

InitiativeResult InitiativeManager::SubmitProposal(
    const PrincipalId& owner,
    const std::string& summary,
    const std::string& evidence_hash,
    std::uint64_t now_unix_seconds)
{
    InitiativeResult result;
    const std::string clean_summary = Trim(summary);
    const std::string clean_evidence_hash = Trim(evidence_hash);
    if (sovereign::IsNil(owner) || clean_summary.empty() ||
        clean_evidence_hash.empty())
    {
        result.error = InitiativeError::InvalidArgument;
        return result;
    }

    const std::uint64_t now = now_unix_seconds == 0 ? Now() : now_unix_seconds;
    std::lock_guard lock(mutex_);

    while (!accepted_at_.empty() &&
           now >= accepted_at_.front() &&
           now - accepted_at_.front() >= kRateWindowSeconds)
    {
        accepted_at_.pop_front();
    }

    if (IsQuiet(limits_.quiet_hours, now))
    {
        result.error = InitiativeError::QuietHours;
        return result;
    }
    if (accepted_at_.size() >= limits_.hourly_limit)
    {
        result.error = InitiativeError::RateLimited;
        return result;
    }

    auto generated_id = NewId();
    if (!generated_id.Ok())
    {
        result.error = InitiativeError::EntropyUnavailable;
        return result;
    }
    Proposal proposal;
    proposal.id = generated_id.value;
    proposal.owner = owner;
    proposal.summary = clean_summary;
    proposal.evidence_hash = clean_evidence_hash;
    proposal.evidence_gate = kGovernanceEvidenceGate;
    proposal.created_unix_seconds = now;
    proposals_.push_back(proposal);
    accepted_at_.push_back(now);
    if (!SaveLocked())
    {
        proposals_.pop_back();
        accepted_at_.pop_back();
        result.error = InitiativeError::StorageFailure;
        return result;
    }
    result.value = std::move(proposal);
    return result;
}

bool InitiativeManager::MarkProposal(
    const AnalysisId& id,
    ProposalStatus status)
{
    if (status == ProposalStatus::Proposed ||
        status > ProposalStatus::Expired)
    {
        return false;
    }

    std::lock_guard lock(mutex_);
    const auto proposal = std::find_if(
        proposals_.begin(),
        proposals_.end(),
        [&id](const Proposal& item) { return item.id.bytes == id.bytes; });
    if (proposal == proposals_.end() ||
        proposal->status != ProposalStatus::Proposed ||
        (status == ProposalStatus::Accepted && proposal->evidence_hash.empty()))
    {
        return false;
    }

    proposal->status = status;
    proposal->approved = status == ProposalStatus::Accepted;
    if (!SaveLocked())
    {
        proposal->status = ProposalStatus::Proposed;
        proposal->approved = false;
        return false;
    }
    return true;
}

std::vector<Proposal> InitiativeManager::List() const
{
    std::lock_guard lock(mutex_);
    return proposals_;
}

} // namespace sovereign::cognitive
