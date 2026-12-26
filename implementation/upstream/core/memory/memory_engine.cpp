#include "memory_engine.hpp"

#include <chrono>
#include <fstream>
#include <sstream>
#include <cmath>
#include <algorithm>
#include <iomanip>
#include <limits>

namespace sovereign::memory
{
namespace
{

const char* RetentionClassName(RetentionClass retention_class)
{
    switch (retention_class)
    {
    case RetentionClass::Ephemeral: return "ephemeral";
    case RetentionClass::Session: return "session";
    case RetentionClass::Durable: return "durable";
    case RetentionClass::FreeFormHarvest: return "free-form-harvest";
    case RetentionClass::AdversarialSealed: return "adversarial-sealed";
    case RetentionClass::Unspecified:
    default: return "unspecified";
    }
}

RetentionClass ParseRetentionClass(const std::string& value)
{
    if (value == "ephemeral") return RetentionClass::Ephemeral;
    if (value == "session") return RetentionClass::Session;
    if (value == "durable") return RetentionClass::Durable;
    if (value == "free-form-harvest") return RetentionClass::FreeFormHarvest;
    if (value == "adversarial-sealed") return RetentionClass::AdversarialSealed;
    return RetentionClass::Unspecified;
}

const char* ConsentStateName(MemoryConsentState consent_state)
{
    switch (consent_state)
    {
    case MemoryConsentState::Granted: return "granted";
    case MemoryConsentState::Revoked: return "revoked";
    case MemoryConsentState::NotGranted:
    default: return "not-granted";
    }
}

MemoryConsentState ParseConsentState(const std::string& value)
{
    if (value == "granted") return MemoryConsentState::Granted;
    if (value == "revoked") return MemoryConsentState::Revoked;
    return MemoryConsentState::NotGranted;
}

const char* DeletionStateName(MemoryDeletionState deletion_state)
{
    switch (deletion_state)
    {
    case MemoryDeletionState::DeletePending: return "delete-pending";
    case MemoryDeletionState::Deleted: return "deleted";
    case MemoryDeletionState::Active:
    default: return "active";
    }
}

MemoryDeletionState ParseDeletionState(const std::string& value)
{
    if (value == "delete-pending") return MemoryDeletionState::DeletePending;
    if (value == "deleted") return MemoryDeletionState::Deleted;
    return MemoryDeletionState::Active;
}

std::string Hex(const std::array<std::uint8_t, 16>& b)
{
    static constexpr char k[] = "0123456789abcdef";
    std::string o(32, '0');
    for (std::size_t i = 0; i < 16; ++i)
    {
        o[i * 2] = k[(b[i] >> 4) & 0xF];
        o[i * 2 + 1] = k[b[i] & 0xF];
    }
    return o;
}

bool Unhex(const std::string& h, std::array<std::uint8_t, 16>& b)
{
    if (h.size() != 32) return false;
    auto n = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < 16; ++i)
    {
        int hi = n(h[i * 2]), lo = n(h[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        b[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}

std::string Esc(const std::string& s)
{
    std::string o;
    for (char c : s)
    {
        if (c == '|' || c == '\\' || c == '\n' || c == ',')
        {
            o.push_back('\\');
            if (c == '\n') o.push_back('n');
            else o.push_back(c);
        }
        else o.push_back(c);
    }
    return o;
}

std::string Unesc(const std::string& s)
{
    std::string o;
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '\\' && i + 1 < s.size())
        {
            ++i;
            o.push_back(s[i] == 'n' ? '\n' : s[i]);
        }
        else o.push_back(s[i]);
    }
    return o;
}

std::string JoinTags(const std::vector<std::string>& tags)
{
    std::string o;
    for (std::size_t i = 0; i < tags.size(); ++i)
    {
        if (i) o.push_back(',');
        o += Esc(tags[i]);
    }
    return o;
}

std::vector<std::string> SplitTags(const std::string& s)
{
    std::vector<std::string> tags;
    std::string cur;
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '\\' && i + 1 < s.size())
        {
            cur.push_back(s[i++]);
            cur.push_back(s[i]);
        }
        else if (s[i] == ',')
        {
            tags.push_back(Unesc(cur));
            cur.clear();
        }
        else cur.push_back(s[i]);
    }
    if (!cur.empty() || !s.empty()) tags.push_back(Unesc(cur));
    return tags;
}

} // namespace

MemoryEngine::MemoryEngine(common::SecureRandomBytesProvider provider)
    : random_bytes_provider_(provider)
{
}

Result<RecordId> MemoryEngine::NewId() const
{
    Result<RecordId> result;
    if (!common::FillSecureRandomBytes(result.value.bytes, random_bytes_provider_))
        result.error = MemoryError::EntropyUnavailable;
    return result;
}

std::uint64_t MemoryEngine::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

MemoryError MemoryEngine::Open(const std::filesystem::path& directory)
{
    std::lock_guard lock(mutex_);
    directory_ = directory;
    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    if (ec) return MemoryError::StorageFailure;
    open_ = true;
    return Load();
}

void MemoryEngine::Close() noexcept
{
    std::lock_guard lock(mutex_);
    if (open_) static_cast<void>(Save());
    open_ = false;
}

MemoryError MemoryEngine::Load()
{
    records_.clear();
    std::ifstream in(directory_ / "records.dat");
    std::string line;
    while (std::getline(in, line))
    {
        if (line.empty()) continue;
        std::vector<std::string> p;
        std::string cur;
        for (std::size_t i = 0; i < line.size(); ++i)
        {
            if (line[i] == '\\' && i + 1 < line.size())
            {
                cur.push_back(line[i++]);
                cur.push_back(line[i]);
            }
            else if (line[i] == '|')
            {
                p.push_back(cur);
                cur.clear();
            }
            else cur.push_back(line[i]);
        }
        p.push_back(cur);
        if (p.size() < 5) continue;
        MemoryRecord r;
        if (!Unhex(p[0], r.id.bytes)) continue;
        static_cast<void>(Unhex(p[1], r.author.bytes));
        r.created_unix_seconds = std::stoull(p[2]);
        r.tags = SplitTags(p[3]);
        r.body = Unesc(p[4]);
        if (p.size() >= 6) r.importance = std::stod(p[5]);
        if (p.size() >= 7) r.last_access_unix_seconds = std::stoull(p[6]);
        if (p.size() >= 8) r.access_count = static_cast<std::uint32_t>(std::stoul(p[7]));
        if (p.size() >= 9) r.metadata.provenance = Unesc(p[8]);
        if (p.size() >= 10) r.metadata.owner = Unesc(p[9]);
        if (p.size() >= 11) r.metadata.workspace = Unesc(p[10]);
        if (p.size() >= 12) r.metadata.source_type = Unesc(p[11]);
        if (p.size() >= 13 && !p[12].empty())
            r.metadata.confidence = std::stod(p[12]);
        if (p.size() >= 14)
            r.metadata.retention_class = ParseRetentionClass(Unesc(p[13]));
        if (p.size() >= 15) r.metadata.consent_basis = Unesc(p[14]);
        if (p.size() >= 16) r.metadata.access_scope = Unesc(p[15]);
        if (p.size() >= 17) r.metadata.deletion_behavior = Unesc(p[16]);
        for (std::size_t i = 17; i < p.size(); ++i)
        {
            const auto separator = p[i].find('=');
            if (separator == std::string::npos) continue;
            const std::string name = p[i].substr(0, separator);
            const std::string value = Unesc(p[i].substr(separator + 1));
            if (name == "consent_state")
                r.metadata.consent_state = ParseConsentState(value);
            else if (name == "deletion_state")
                r.metadata.deletion_state = ParseDeletionState(value);
        }
        records_.push_back(r);
    }
    return MemoryError::Ok;
}

MemoryError MemoryEngine::Save() const
{
    std::ofstream out(directory_ / "records.dat", std::ios::trunc);
    if (!out) return MemoryError::StorageFailure;
    for (const auto& r : records_)
    {
        out << Hex(r.id.bytes) << '|'
            << Hex(r.author.bytes) << '|'
            << r.created_unix_seconds << '|'
            << JoinTags(r.tags) << '|'
            << Esc(r.body) << '|'
            << r.importance << '|'
            << r.last_access_unix_seconds << '|'
            << r.access_count << '|'
            << Esc(r.metadata.provenance) << '|'
            << Esc(r.metadata.owner) << '|'
            << Esc(r.metadata.workspace) << '|'
            << Esc(r.metadata.source_type) << '|';
        if (r.metadata.confidence)
        {
            std::ostringstream confidence;
            confidence << std::setprecision(std::numeric_limits<double>::max_digits10)
                       << *r.metadata.confidence;
            out << confidence.str();
        }
        out << '|'
            << RetentionClassName(r.metadata.retention_class) << '|'
            << Esc(r.metadata.consent_basis) << '|'
            << Esc(r.metadata.access_scope) << '|'
            << Esc(r.metadata.deletion_behavior) << '|'
            << "consent_state=" << ConsentStateName(r.metadata.consent_state) << '|'
            << "deletion_state=" << DeletionStateName(r.metadata.deletion_state) << '\n';
    }
    return MemoryError::Ok;
}

Result<RecordId> MemoryEngine::Append(const MemoryRecord& record)
{
    std::lock_guard lock(mutex_);
    Result<RecordId> result;
    if (!open_ || record.body.empty())
    {
        result.error = MemoryError::InvalidArgument;
        return result;
    }
    const auto retention_decision = ValidateMemoryRetention(record.metadata);
    if (retention_decision == MemoryRetentionDecision::ConsentRequired)
    {
        result.error = MemoryError::ConsentRequired;
        return result;
    }
    if (retention_decision == MemoryRetentionDecision::RetentionDenied)
    {
        result.error = MemoryError::RetentionDenied;
        return result;
    }
    MemoryRecord r = record;
    bool nil_id = true;
    for (auto b : r.id.bytes) if (b) { nil_id = false; break; }
    if (nil_id)
    {
        auto generated_id = NewId();
        if (!generated_id.Ok())
        {
            result.error = generated_id.error;
            return result;
        }
        r.id = generated_id.value;
    }
    if (r.created_unix_seconds == 0)
    {
        r.created_unix_seconds = Now();
    }
    if (r.last_access_unix_seconds == 0)
        r.last_access_unix_seconds = r.created_unix_seconds;
    if (r.importance <= 0.0)
        r.importance = 0.5;
    records_.push_back(r);
    if (Save() != MemoryError::Ok)
    {
        records_.pop_back();
        result.error = MemoryError::StorageFailure;
        return result;
    }
    result.value = r.id;
    return result;
}

Result<MemoryRecord> MemoryEngine::Get(const RecordId& id) const
{
    std::lock_guard lock(mutex_);
    Result<MemoryRecord> result;
    for (const auto& r : records_)
    {
        if (r.id == id)
        {
            result.value = r;
            return result;
        }
    }
    result.error = MemoryError::NotFound;
    return result;
}

Result<void> MemoryEngine::Delete(const RecordId& id)
{
    std::lock_guard lock(mutex_);
    Result<void> result;
    for (auto& record : records_)
    {
        if (!(record.id == id))
            continue;

        const auto previous_state = record.metadata.deletion_state;
        if (previous_state != MemoryDeletionState::Deleted)
            record.metadata.deletion_state = MemoryDeletionState::DeletePending;
        if (Save() != MemoryError::Ok)
        {
            record.metadata.deletion_state = previous_state;
            result.error = MemoryError::StorageFailure;
        }
        return result;
    }
    result.error = MemoryError::NotFound;
    return result;
}

Result<std::uint32_t> MemoryEngine::DeleteByOwner(const std::string& owner)
{
    std::lock_guard lock(mutex_);
    Result<std::uint32_t> result;
    if (owner.empty())
    {
        result.error = MemoryError::InvalidArgument;
        return result;
    }

    const auto previous_records = records_;
    for (auto& record : records_)
    {
        if (record.metadata.owner == owner &&
            record.metadata.deletion_state != MemoryDeletionState::Deleted)
        {
            record.metadata.deletion_state = MemoryDeletionState::DeletePending;
            ++result.value;
        }
    }
    if (Save() != MemoryError::Ok)
    {
        records_ = previous_records;
        result.value = 0;
        result.error = MemoryError::StorageFailure;
    }
    return result;
}

Result<std::uint32_t> MemoryEngine::DeleteByWorkspace(
    const std::string& workspace)
{
    std::lock_guard lock(mutex_);
    Result<std::uint32_t> result;
    if (workspace.empty())
    {
        result.error = MemoryError::InvalidArgument;
        return result;
    }

    const auto previous_records = records_;
    for (auto& record : records_)
    {
        if (record.metadata.workspace == workspace &&
            record.metadata.deletion_state != MemoryDeletionState::Deleted)
        {
            record.metadata.deletion_state = MemoryDeletionState::DeletePending;
            ++result.value;
        }
    }
    if (Save() != MemoryError::Ok)
    {
        records_ = previous_records;
        result.value = 0;
        result.error = MemoryError::StorageFailure;
    }
    return result;
}

Result<std::uint32_t> MemoryEngine::RevokeConsent(
    const std::string& consent_basis)
{
    std::lock_guard lock(mutex_);
    Result<std::uint32_t> result;
    if (consent_basis.empty())
    {
        result.error = MemoryError::InvalidArgument;
        return result;
    }

    const auto previous_records = records_;
    for (auto& record : records_)
    {
        if (record.metadata.consent_basis == consent_basis)
        {
            record.metadata.consent_state = MemoryConsentState::Revoked;
            if (record.metadata.deletion_state != MemoryDeletionState::Deleted)
                record.metadata.deletion_state = MemoryDeletionState::DeletePending;
            ++result.value;
        }
    }
    if (Save() != MemoryError::Ok)
    {
        records_ = previous_records;
        result.value = 0;
        result.error = MemoryError::StorageFailure;
    }
    return result;
}

Result<std::uint32_t> MemoryEngine::PurgeDeleted()
{
    std::lock_guard lock(mutex_);
    Result<std::uint32_t> result;
    const auto previous_records = records_;
    const auto kept_end = std::remove_if(
        records_.begin(), records_.end(), [&result](const MemoryRecord& record) {
            const bool should_purge =
                record.metadata.deletion_state == MemoryDeletionState::DeletePending ||
                record.metadata.deletion_state == MemoryDeletionState::Deleted;
            if (should_purge)
                ++result.value;
            return should_purge;
        });
    records_.erase(kept_end, records_.end());
    if (Save() != MemoryError::Ok)
    {
        records_ = previous_records;
        result.value = 0;
        result.error = MemoryError::StorageFailure;
    }
    return result;
}

Result<std::vector<MemoryRecord>> MemoryEngine::ListByTag(
    const std::string& tag) const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<MemoryRecord>> result;
    for (const auto& r : records_)
    {
        for (const auto& t : r.tags)
        {
            if (t == tag)
            {
                result.value.push_back(r);
                break;
            }
        }
    }
    return result;
}

Result<std::vector<MemoryRecord>> MemoryEngine::ListAll() const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<MemoryRecord>> result;
    result.value = records_;
    return result;
}

Result<std::vector<MemoryRecord>> MemoryEngine::ListSystemScope() const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<MemoryRecord>> result;
    for (const auto& record : records_)
    {
        if (record.metadata.workspace.empty() || record.metadata.workspace == "system")
            result.value.push_back(record);
    }
    return result;
}


Result<std::vector<MemoryRecord>> MemoryEngine::Search(
    const std::string& query,
    const std::string& workspace,
    std::size_t max_results) const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<MemoryRecord>> result;
    if (query.empty() || workspace.empty())
    {
        result.error = MemoryError::InvalidArgument;
        return result;
    }
    if (max_results == 0)
        return result;
    for (const auto& r : records_)
    {
        if (r.metadata.workspace != workspace)
            continue;
        bool hit = r.body.find(query) != std::string::npos;
        if (!hit)
        {
            for (const auto& tag : r.tags)
            {
                if (tag.find(query) != std::string::npos)
                {
                    hit = true;
                    break;
                }
            }
        }
        if (hit) {
            result.value.push_back(r);
            if (result.value.size() >= max_results)
                break;
        }
    }
    return result;
}

double MemoryEngine::AgeScore(const MemoryRecord& r, std::uint64_t now_unix)
{
    const std::uint64_t base = r.last_access_unix_seconds
                                   ? r.last_access_unix_seconds
                                   : r.created_unix_seconds;
    const double age_days =
        now_unix > base ? static_cast<double>(now_unix - base) / 86400.0 : 0.0;
    // exponential decay half-life ~30 days, boosted by access_count
    const double decay = std::exp(-age_days / 30.0);
    const double boost = 1.0 + 0.05 * static_cast<double>(r.access_count);
    double s = r.importance * decay * boost;
    if (s < 0) s = 0;
    if (s > 1) s = 1;
    return s;
}

Result<void> MemoryEngine::Touch(const RecordId& id)
{
    std::lock_guard lock(mutex_);
    Result<void> result;
    for (auto& r : records_)
    {
        if (r.id == id)
        {
            r.last_access_unix_seconds = Now();
            ++r.access_count;
            if (Save() != MemoryError::Ok)
                result.error = MemoryError::StorageFailure;
            return result;
        }
    }
    result.error = MemoryError::NotFound;
    return result;
}

Result<void> MemoryEngine::SetImportance(const RecordId& id, double importance)
{
    std::lock_guard lock(mutex_);
    Result<void> result;
    if (importance < 0.0 || importance > 1.0)
    {
        result.error = MemoryError::InvalidArgument;
        return result;
    }
    for (auto& r : records_)
    {
        if (r.id == id)
        {
            r.importance = importance;
            if (Save() != MemoryError::Ok)
                result.error = MemoryError::StorageFailure;
            return result;
        }
    }
    result.error = MemoryError::NotFound;
    return result;
}

Result<std::vector<ScoredRecord>> MemoryEngine::Ranked(std::size_t limit) const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<ScoredRecord>> result;
    const auto now = Now();
    for (const auto& r : records_)
    {
        ScoredRecord s;
        s.record = r;
        s.score = AgeScore(r, now);
        result.value.push_back(std::move(s));
    }
    std::sort(result.value.begin(), result.value.end(),
              [](const ScoredRecord& a, const ScoredRecord& b) {
                  return a.score > b.score;
              });
    if (result.value.size() > limit)
        result.value.resize(limit);
    return result;
}

Result<std::uint32_t> MemoryEngine::PruneBelow(double min_score)
{
    std::lock_guard lock(mutex_);
    Result<std::uint32_t> result;
    const auto now = Now();
    std::vector<MemoryRecord> keep;
    std::uint32_t removed = 0;
    for (const auto& r : records_)
    {
        if (AgeScore(r, now) < min_score)
            ++removed;
        else
            keep.push_back(r);
    }
    records_.swap(keep);
    if (Save() != MemoryError::Ok)
    {
        result.error = MemoryError::StorageFailure;
        return result;
    }
    result.value = removed;
    return result;
}


Result<std::vector<MemoryRecord>> MemoryEngine::ListByFacet(const std::string& facet) const
{
    if (!IsKnownFacet(facet))
    {
        Result<std::vector<MemoryRecord>> r;
        r.error = MemoryError::InvalidArgument;
        return r;
    }
    return ListByTag(FacetTag(facet));
}

Result<std::vector<FacetCount>> MemoryEngine::CountByFacet() const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<FacetCount>> r;
    if (!open_)
    {
        r.error = MemoryError::StorageFailure;
        return r;
    }
    for (const char* f : kAllFacets)
    {
        FacetCount c;
        c.facet = f;
        const std::string tag = FacetTag(f);
        for (const auto& rec : records_)
        {
            for (const auto& t : rec.tags)
            {
                if (t == tag)
                {
                    ++c.count;
                    break;
                }
            }
        }
        r.value.push_back(std::move(c));
    }
    r.error = MemoryError::Ok;
    return r;
}

} // namespace sovereign::memory
