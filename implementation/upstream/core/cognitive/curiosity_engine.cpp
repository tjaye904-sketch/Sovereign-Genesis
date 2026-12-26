#include "curiosity_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>

namespace sovereign::cognitive
{
namespace
{
constexpr char kInvestigationFileHeader[] = "SOVEREIGN_CURIOSITY_INVESTIGATIONS_V1";
constexpr std::size_t kMaxInvestigationQuestions = 3;
constexpr std::size_t kMaxFindingsBytes = 4096;
constexpr std::size_t kMaxActiveInvestigationSessions = 3;

std::string Trim(const std::string& value)
{
    std::string out = value;
    while (!out.empty() && (out.front() == ' ' || out.front() == '\t' ||
                           out.front() == '\n' || out.front() == '\r'))
    {
        out.erase(out.begin());
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t' ||
                           out.back() == '\n' || out.back() == '\r'))
    {
        out.pop_back();
    }
    return out;
}

std::string ReadValueAfterPrefix(const std::string& body, const std::string& prefix)
{
    if (body.rfind(prefix, 0) != 0)
        return {};
    return body.substr(prefix.size());
}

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

bool SplitSessionFields(const std::string& line, std::vector<std::string>& fields)
{
    fields.clear();
    std::size_t start = 0;
    while (true)
    {
        const auto separator = line.find('|', start);
        if (separator == std::string::npos)
        {
            fields.push_back(line.substr(start));
            return fields.size() == 10;
        }
        fields.push_back(line.substr(start, separator - start));
        if (fields.size() >= 10)
            return false;
        start = separator + 1;
    }
}

bool ReadSessions(
    const std::filesystem::path& file,
    std::vector<CuriosityInvestigationSession>& sessions)
{
    std::ifstream input(file, std::ios::binary);
    if (!input)
        return false;

    std::string line;
    if (!std::getline(input, line) || line != kInvestigationFileHeader)
        return false;

    std::vector<CuriosityInvestigationSession> loaded;
    while (std::getline(input, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;

        std::vector<std::string> fields;
        if (!SplitSessionFields(line, fields))
            return false;

        CuriosityInvestigationSession session;
        unsigned long status = 0;
        try
        {
            std::size_t parsed = 0;
            const auto created_time = std::stoull(fields[5], &parsed);
            if (parsed != fields[5].size())
                return false;
            status = std::stoul(fields[2], &parsed);
            if (parsed != fields[2].size() ||
                status > static_cast<unsigned long>(CuriosityInvestigationStatus::Rejected))
            {
                return false;
            }
            session.created_unix_seconds = created_time;
        }
        catch (...)
        {
            return false;
        }

        if (!sovereign::FromHex(fields[0], session.id.bytes) ||
            !HexDecode(fields[1], session.topic) ||
            !HexDecode(fields[3], session.reviewed_by) ||
            !HexDecode(fields[4], session.governance_decision_id) ||
            !HexDecode(fields[6], session.findings) ||
            session.topic.empty() ||
            session.findings.size() > kMaxFindingsBytes)
        {
            return false;
        }
        session.status = static_cast<CuriosityInvestigationStatus>(status);
        for (std::size_t i = 7; i < fields.size(); ++i)
        {
            std::string question;
            if (!HexDecode(fields[i], question))
                return false;
            if (question.empty())
            {
                if (std::any_of(fields.begin() + static_cast<std::ptrdiff_t>(i + 1),
                                fields.end(),
                                [](const std::string& field) { return !field.empty(); }))
                    return false;
                break;
            }
            session.questions.push_back(std::move(question));
        }
        if ((session.status == CuriosityInvestigationStatus::Proposed &&
             (!session.reviewed_by.empty() || !session.governance_decision_id.empty() ||
              !session.findings.empty())) ||
            (session.status == CuriosityInvestigationStatus::Running &&
             (session.reviewed_by.empty() || session.governance_decision_id.empty() ||
              !session.findings.empty())) ||
            (session.status == CuriosityInvestigationStatus::Reintegrated &&
             (session.reviewed_by.empty() || session.governance_decision_id.empty() ||
              session.findings.empty())) ||
            (session.status == CuriosityInvestigationStatus::Rejected &&
             (session.reviewed_by.empty() || session.governance_decision_id.empty() ||
              !session.findings.empty())) ||
            session.questions.empty())
        {
            return false;
        }
        if (std::any_of(loaded.begin(), loaded.end(), [&](const CuriosityInvestigationSession& existing) {
                return existing.id.bytes == session.id.bytes;
            }))
        {
            return false;
        }
        loaded.push_back(std::move(session));
    }
    if (input.bad())
        return false;

    sessions = std::move(loaded);
    return true;
}

std::uint64_t NowUnixSeconds()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

} // namespace

Result<AnalysisId> CuriosityEngine::NewId() const
{
    return GenerateAnalysisId(random_bytes_provider_);
}

std::uint64_t CuriosityEngine::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

std::string CuriosityEngine::NormalizeTopic(const std::string& topic)
{
    return Trim(topic);
}

std::string BackgroundDiscoveryQueue::NormalizeTopic(const std::string& topic)
{
    return Trim(topic);
}

void BackgroundDiscoveryQueue::Enqueue(
    const std::string& topic,
    double priority,
    std::uint64_t now)
{
    const std::string normalized = NormalizeTopic(topic);
    if (normalized.empty())
    {
        return;
    }

    const std::uint64_t current_time = now == 0 ? NowUnixSeconds() : now;
    for (auto& entry : entries_)
    {
        if (entry.topic == normalized)
        {
            entry.priority = std::max(entry.priority, priority);
            entry.attempts += 1;
            entry.next_run_unix_seconds = current_time + 60;
            return;
        }
    }

    DiscoveryQueueEntry entry;
    entry.topic = normalized;
    entry.priority = priority;
    entry.created_unix_seconds = current_time;
    entry.next_run_unix_seconds = current_time + 60;
    entry.attempts = 1;
    entries_.push_back(entry);
}

std::vector<DiscoveryQueueEntry> BackgroundDiscoveryQueue::Snapshot() const
{
    std::vector<DiscoveryQueueEntry> copy = entries_;
    std::sort(copy.begin(), copy.end(), [](const DiscoveryQueueEntry& lhs, const DiscoveryQueueEntry& rhs) {
        if (lhs.priority != rhs.priority)
            return lhs.priority > rhs.priority;
        return lhs.created_unix_seconds < rhs.created_unix_seconds;
    });
    return copy;
}

std::vector<DiscoveryQueueEntry> BackgroundDiscoveryQueue::PopReady(
    std::uint64_t now,
    std::size_t max)
{
    std::vector<DiscoveryQueueEntry> ready;
    auto it = entries_.begin();
    while (it != entries_.end() && ready.size() < max)
    {
        if (it->next_run_unix_seconds <= now)
        {
            ready.push_back(*it);
            it = entries_.erase(it);
        }
        else
        {
            ++it;
        }
    }
    return ready;
}

bool BackgroundDiscoveryQueue::Empty() const noexcept
{
    return entries_.empty();
}

MemoryBackedInterestGraph::MemoryBackedInterestGraph(
    sovereign::memory::MemoryEngine* memory)
    : memory_(memory)
{
}

std::string MemoryBackedInterestGraph::NormalizeTopic(const std::string& topic)
{
    return Trim(topic);
}

bool MemoryBackedInterestGraph::IsInterestRecord(
    const sovereign::memory::MemoryRecord& record)
{
    return std::find(record.tags.begin(), record.tags.end(), "interest") != record.tags.end() ||
           std::find(record.tags.begin(), record.tags.end(), "graph") != record.tags.end();
}

InterestGraphEntry MemoryBackedInterestGraph::ParseRecord(
    const sovereign::memory::MemoryRecord& record)
{
    InterestGraphEntry value;
    if (record.body.empty())
        return value;

    const std::string prefix = "interest:";
    std::string interest_text = ReadValueAfterPrefix(record.body, prefix);
    if (interest_text.empty())
    {
        const auto topic_pos = record.body.find("|topic=");
        if (topic_pos != std::string::npos)
            interest_text = record.body.substr(topic_pos + 7);
    }

    std::string topic = interest_text;
    const auto score_separator = topic.find("|score=");
    if (score_separator != std::string::npos)
    {
        topic = Trim(topic.substr(0, score_separator));
    }
    const auto mentions_separator = topic.find("|mentions=");
    if (mentions_separator != std::string::npos)
    {
        topic = Trim(topic.substr(0, mentions_separator));
    }

    if (!topic.empty())
    {
        topic = Trim(topic);
        const auto score_pos = record.body.find("score=");
        const auto mentions_pos = record.body.find("mentions=");
        value.topic = topic;
        if (score_pos != std::string::npos)
        {
            const std::string score_value = record.body.substr(score_pos + 6);
            const auto end = score_value.find('|');
            const std::string score_text = end == std::string::npos ? score_value : score_value.substr(0, end);
            value.score = std::stod(score_text);
        }
        if (mentions_pos != std::string::npos)
        {
            const std::string mentions_value = record.body.substr(mentions_pos + 9);
            const auto end = mentions_value.find('|');
            const std::string mentions_text = end == std::string::npos ? mentions_value : mentions_value.substr(0, end);
            value.mentions = static_cast<std::uint32_t>(std::stoul(mentions_text));
        }
        value.last_seen_unix_seconds = record.created_unix_seconds;
    }
    return value;
}

void MemoryBackedInterestGraph::Observe(
    const std::string& topic,
    double weight,
    std::uint64_t now)
{
    const std::string normalized = NormalizeTopic(topic);
    if (normalized.empty())
    {
        return;
    }

    const std::uint64_t current_time = now == 0 ? NowUnixSeconds() : now;
    auto found = std::find_if(entries_.begin(), entries_.end(), [&](const InterestGraphEntry& item) {
        return item.topic == normalized;
    });
    if (found == entries_.end())
    {
        InterestGraphEntry entry;
        entry.topic = normalized;
        entry.score = std::max(0.0, weight);
        entry.mentions = 1;
        entry.last_seen_unix_seconds = current_time;
        entries_.push_back(entry);
    }
    else
    {
        found->score += std::max(0.0, weight);
        found->mentions += 1;
        found->last_seen_unix_seconds = current_time;
    }

    if (memory_ != nullptr)
    {
        sovereign::memory::MemoryRecord rec;
        rec.author = sovereign::PrincipalId{};
        rec.tags = {"cognitive", "interest", "graph"};
        rec.body = "interest:" + normalized + "|score=" + std::to_string(std::max(0.0, weight)) + "|mentions=1";
        rec.importance = std::clamp(std::max(0.0, weight), 0.0, 1.0);
        rec.created_unix_seconds = current_time;
        static_cast<void>(memory_->Append(rec));
    }
}

std::vector<InterestGraphEntry> MemoryBackedInterestGraph::TopTopics(
    std::size_t limit) const
{
    std::map<std::string, InterestGraphEntry> merged;
    for (const auto& entry : entries_)
    {
        merged[entry.topic] = entry;
    }
    if (memory_ != nullptr)
    {
        const auto all = memory_->ListSystemScope();
        if (all.Ok())
        {
            for (const auto& record : all.value)
            {
                if (!IsInterestRecord(record))
                    continue;
                const auto parsed = ParseRecord(record);
                if (parsed.topic.empty())
                    continue;
                auto it = merged.find(parsed.topic);
                if (it == merged.end())
                {
                    merged[parsed.topic] = parsed;
                }
                else
                {
                    it->second.score += parsed.score;
                    it->second.mentions += parsed.mentions;
                    it->second.last_seen_unix_seconds = std::max(
                        it->second.last_seen_unix_seconds,
                        parsed.last_seen_unix_seconds);
                }
            }
        }
    }

    std::vector<InterestGraphEntry> items;
    items.reserve(merged.size());
    for (const auto& [topic, entry] : merged)
    {
        items.push_back(entry);
    }
    std::sort(items.begin(), items.end(), [](const InterestGraphEntry& lhs, const InterestGraphEntry& rhs) {
        if (lhs.score != rhs.score)
            return lhs.score > rhs.score;
        return lhs.last_seen_unix_seconds > rhs.last_seen_unix_seconds;
    });
    if (limit > 0 && items.size() > limit)
        items.resize(limit);
    return items;
}

bool MemoryBackedInterestGraph::HasTopic(const std::string& topic) const
{
    const std::string normalized = NormalizeTopic(topic);
    return std::any_of(entries_.begin(), entries_.end(), [&](const InterestGraphEntry& item) {
        return item.topic == normalized;
    });
}

CuriosityEngine::CuriosityEngine(
    sovereign::memory::MemoryEngine* memory,
    common::SecureRandomBytesProvider provider)
    : memory_(memory)
    , interest_graph_(memory)
    , random_bytes_provider_(provider)
{
}

bool CuriosityEngine::Open(const std::filesystem::path& directory)
{
    if (directory.empty())
        return false;
    if (!investigation_file_.empty() && !Save())
        return false;

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
        return false;

    const auto file = directory / "curiosity_investigations.db";
    const bool file_exists = std::filesystem::exists(file, ec);
    if (ec)
        return false;

    const auto previous_file = investigation_file_;
    const auto previous_sessions = investigation_sessions_;
    investigation_file_ = file;
    if (!Load() || (!file_exists && !Save()))
    {
        investigation_file_ = previous_file;
        investigation_sessions_ = previous_sessions;
        return false;
    }
    return true;
}

bool CuriosityEngine::Close()
{
    if (!Save())
        return false;
    investigation_file_.clear();
    return true;
}

bool CuriosityEngine::Save() const
{
    if (investigation_file_.empty())
        return true;

    const auto temporary_file = investigation_file_.string() + ".tmp";
    bool written = false;
    {
        std::ofstream output(temporary_file, std::ios::binary | std::ios::trunc);
        if (!output)
            return false;

        output << kInvestigationFileHeader << '\n';
        for (const auto& session : investigation_sessions_)
        {
            output << sovereign::ToHex(session.id.bytes) << '|'
                   << HexEncode(session.topic) << '|'
                   << static_cast<unsigned int>(session.status) << '|'
                   << HexEncode(session.reviewed_by) << '|'
                   << HexEncode(session.governance_decision_id) << '|'
                   << session.created_unix_seconds << '|'
                   << HexEncode(session.findings);
            for (std::size_t i = 0; i < kMaxInvestigationQuestions; ++i)
            {
                output << '|'
                       << HexEncode(i < session.questions.size()
                                        ? session.questions[i]
                                        : std::string{});
            }
            output << '\n';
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
    std::filesystem::rename(temporary_file, investigation_file_, ec);
    if (ec)
    {
        std::filesystem::remove(temporary_file, ec);
        return false;
    }
    return true;
}

bool CuriosityEngine::Load()
{
    if (investigation_file_.empty())
        return true;

    std::error_code ec;
    const bool file_exists = std::filesystem::exists(investigation_file_, ec);
    if (ec)
        return false;
    if (!file_exists)
    {
        investigation_sessions_.clear();
        return true;
    }

    std::vector<CuriosityInvestigationSession> loaded;
    if (!ReadSessions(investigation_file_, loaded))
        return false;

    investigation_sessions_ = std::move(loaded);
    return true;
}

std::vector<std::string> CuriosityEngine::DefaultQuestions(
    const std::string& topic) const
{
    std::vector<std::string> questions;
    const std::string clean = NormalizeTopic(topic);

    if (clean.empty())
    {
        questions.push_back("What is the current state of the system?");
        questions.push_back("What evidence would change the current assessment?");
        questions.push_back("What constraints or risks matter most?");
        return questions;
    }

    questions.push_back("What is the current baseline for " + clean + "?");
    questions.push_back("What evidence or signals would change the answer for " + clean + "?");
    questions.push_back("What assumptions or constraints matter most for " + clean + "?");
    return questions;
}

void CuriosityEngine::QueueDiscovery(
    const std::string& topic,
    double priority)
{
    discovery_queue_.Enqueue(topic, priority, Now());
}

std::vector<DiscoveryQueueEntry> CuriosityEngine::DiscoveryQueueSnapshot() const
{
    return discovery_queue_.Snapshot();
}

std::vector<DiscoveryQueueEntry> CuriosityEngine::NextDiscoveryBatch(
    std::size_t max)
{
    return discovery_queue_.PopReady(Now(), max);
}

void CuriosityEngine::ObserveInterest(const std::string& topic, double weight)
{
    interest_graph_.Observe(topic, weight, Now());
}

std::vector<InterestGraphEntry> CuriosityEngine::InterestGraph(
    std::size_t limit) const
{
    return interest_graph_.TopTopics(limit);
}

Result<CuriosityProposal> CuriosityEngine::Propose(
    const PrincipalId& requester,
    const std::string& topic,
    const std::vector<std::string>& questions)
{
    Result<CuriosityProposal> result;
    std::string clean_topic = NormalizeTopic(topic);
    if (clean_topic.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    auto generated_id = NewId();
    if (!generated_id.Ok())
    {
        result.error = generated_id.error;
        return result;
    }
    CuriosityProposal p;
    p.id = generated_id.value;
    p.requester = requester;
    p.topic = clean_topic;

    std::vector<std::string> generated = questions;
    generated.erase(
        std::remove_if(generated.begin(), generated.end(), [](const std::string& q) {
            return q.empty();
        }),
        generated.end());
    if (generated.empty())
    {
        generated = DefaultQuestions(clean_topic);
    }
    p.questions = std::move(generated);
    p.created_unix_seconds = Now();

    QueueDiscovery(clean_topic, 0.8);
    ObserveInterest(clean_topic, 1.0);

    if (memory_ != nullptr)
    {
        sovereign::memory::MemoryRecord rec;
        rec.author = requester;
        rec.tags = {"cognitive", "curiosity"};
        rec.body = "topic:" + p.topic;
        rec.importance = 0.8;
        static_cast<void>(memory_->Append(rec));
    }

    result.value = p;
    return result;
}

Result<CuriosityInvestigationSession> CuriosityEngine::ProposeNextInvestigation()
{
    Result<CuriosityInvestigationSession> result;
    const auto active_count = static_cast<std::size_t>(std::count_if(
        investigation_sessions_.begin(),
        investigation_sessions_.end(),
        [](const CuriosityInvestigationSession& session) {
            return session.status == CuriosityInvestigationStatus::Proposed ||
                   session.status == CuriosityInvestigationStatus::Running;
        }));
    if (active_count >= kMaxActiveInvestigationSessions)
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    std::string topic;
    const auto is_active = [&](const std::string& candidate) {
        return std::any_of(
            investigation_sessions_.begin(),
            investigation_sessions_.end(),
            [&](const CuriosityInvestigationSession& session) {
                return session.topic == candidate &&
                       (session.status == CuriosityInvestigationStatus::Proposed ||
                        session.status == CuriosityInvestigationStatus::Running);
            });
    };

    const auto now = Now();
    for (const auto& entry : discovery_queue_.Snapshot())
    {
        if (entry.next_run_unix_seconds <= now && !is_active(entry.topic))
        {
            topic = entry.topic;
            break;
        }
    }
    if (topic.empty())
    {
        for (const auto& entry : interest_graph_.TopTopics(1000))
        {
            if (!is_active(entry.topic))
            {
                topic = entry.topic;
                break;
            }
        }
    }
    if (topic.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    Result<AnalysisId> generated_id;
    do
    {
        generated_id = NewId();
        if (!generated_id.Ok())
        {
            result.error = generated_id.error;
            return result;
        }
    } while (std::any_of(
        investigation_sessions_.begin(),
        investigation_sessions_.end(),
        [&](const CuriosityInvestigationSession& existing) {
            return existing.id.bytes == generated_id.value.bytes;
        }));
    CuriosityInvestigationSession session;
    session.id = generated_id.value;
    session.topic = topic;
    session.questions = DefaultQuestions(topic);
    if (session.questions.size() > kMaxInvestigationQuestions)
        session.questions.resize(kMaxInvestigationQuestions);
    session.created_unix_seconds = now;
    investigation_sessions_.push_back(session);
    if (!Save())
    {
        investigation_sessions_.pop_back();
        result.error = CognitiveError::StorageFailure;
        return result;
    }
    result.value = std::move(session);
    return result;
}

Result<void> CuriosityEngine::ApproveInvestigation(
    const AnalysisId& id,
    const std::string& approver,
    const std::string& governance_decision_id)
{
    Result<void> result;
    const std::string clean_approver = Trim(approver);
    const std::string clean_governance_decision_id = Trim(governance_decision_id);
    if (clean_approver.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }
    if (clean_governance_decision_id.empty())
    {
        result.error = CognitiveError::GovernanceRequired;
        return result;
    }

    const auto session = std::find_if(
        investigation_sessions_.begin(),
        investigation_sessions_.end(),
        [&id](const CuriosityInvestigationSession& item) { return item.id.bytes == id.bytes; });
    if (session == investigation_sessions_.end() ||
        session->status != CuriosityInvestigationStatus::Proposed)
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    session->status = CuriosityInvestigationStatus::Running;
    session->reviewed_by = clean_approver;
    session->governance_decision_id = clean_governance_decision_id;
    if (!Save())
    {
        session->status = CuriosityInvestigationStatus::Proposed;
        session->reviewed_by.clear();
        session->governance_decision_id.clear();
        result.error = CognitiveError::StorageFailure;
    }
    return result;
}

Result<void> CuriosityEngine::RejectInvestigation(
    const AnalysisId& id,
    const std::string& reviewer,
    const std::string& governance_decision_id)
{
    Result<void> result;
    const std::string clean_reviewer = Trim(reviewer);
    const std::string clean_governance_decision_id = Trim(governance_decision_id);
    if (clean_reviewer.empty())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }
    if (clean_governance_decision_id.empty())
    {
        result.error = CognitiveError::GovernanceRequired;
        return result;
    }

    const auto session = std::find_if(
        investigation_sessions_.begin(),
        investigation_sessions_.end(),
        [&id](const CuriosityInvestigationSession& item) { return item.id.bytes == id.bytes; });
    if (session == investigation_sessions_.end() ||
        session->status != CuriosityInvestigationStatus::Proposed)
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    session->status = CuriosityInvestigationStatus::Rejected;
    session->reviewed_by = clean_reviewer;
    session->governance_decision_id = clean_governance_decision_id;
    if (!Save())
    {
        session->status = CuriosityInvestigationStatus::Proposed;
        session->reviewed_by.clear();
        session->governance_decision_id.clear();
        result.error = CognitiveError::StorageFailure;
    }
    return result;
}

Result<CuriosityInvestigationSession> CuriosityEngine::ReintegrateFindings(
    const AnalysisId& id,
    const std::string& findings)
{
    Result<CuriosityInvestigationSession> result;
    const std::string clean_findings = Trim(findings);
    if (clean_findings.empty() || clean_findings.size() > kMaxFindingsBytes)
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }

    const auto session = std::find_if(
        investigation_sessions_.begin(),
        investigation_sessions_.end(),
        [&id](const CuriosityInvestigationSession& item) { return item.id.bytes == id.bytes; });
    if (session == investigation_sessions_.end())
    {
        result.error = CognitiveError::InvalidArgument;
        return result;
    }
    if (session->status != CuriosityInvestigationStatus::Running)
    {
        result.error = CognitiveError::NotApproved;
        return result;
    }

    if (memory_ != nullptr)
    {
        sovereign::memory::MemoryRecord record;
        record.author = sovereign::PrincipalId{};
        record.tags = {"cognitive", "curiosity", "investigation"};
        record.body = "investigation:" + sovereign::ToHex(session->id.bytes) +
                      "|topic=" + session->topic + "|findings=" + clean_findings;
        record.importance = 0.8;
        record.created_unix_seconds = Now();
        if (!memory_->Append(record).Ok())
        {
            result.error = CognitiveError::StorageFailure;
            return result;
        }
    }

    const auto previous_findings = session->findings;
    session->findings = clean_findings;
    session->status = CuriosityInvestigationStatus::Reintegrated;
    ObserveInterest(session->topic, 1.0);
    if (!Save())
    {
        session->findings = previous_findings;
        session->status = CuriosityInvestigationStatus::Running;
        result.error = CognitiveError::StorageFailure;
        return result;
    }
    result.value = *session;
    return result;
}

std::vector<CuriosityInvestigationSession> CuriosityEngine::InvestigationSessions() const
{
    return investigation_sessions_;
}

BoundedProbeReport CuriosityEngine::RunBoundedProbe(
    const PrincipalId& requester,
    const std::string& probe_action,
    const std::string& topic)
{
    BoundedProbeReport rep;
    rep.probe_action = probe_action;
    rep.topic = NormalizeTopic(topic);
    if (rep.topic.empty())
    {
        rep.reason = "empty_topic";
        return rep;
    }
    const bool safe_action = (probe_action == "observe" || probe_action == "inspect" ||
                              probe_action == "search" || probe_action == "plan" || probe_action == "chat");
    if (!safe_action)
    {
        rep.reason = "policy_denied_mutating_probe:" + probe_action;
        return rep;
    }
    auto prop = Propose(requester, rep.topic, {});
    if (!prop.Ok())
    {
        rep.reason = "propose_failed";
        return rep;
    }
    ObserveInterest(rep.topic, 1.0);
    QueueDiscovery(rep.topic, 0.7);
    rep.allowed = true;
    rep.questions = prop.value.questions;
    rep.reason = "bounded_probe_allowed";
    return rep;
}

} // namespace sovereign::cognitive
