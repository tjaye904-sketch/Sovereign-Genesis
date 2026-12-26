#include "audit_log.hpp"

#include <chrono>
#include <fstream>
#include <system_error>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <openssl/evp.h>

namespace sovereign::audit
{
namespace
{
bool RestrictFile(const std::filesystem::path& path);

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
    if (h.size() != 32)
        return false;
    auto n = [](char c) {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < 16; ++i)
    {
        int hi = n(h[i * 2]), lo = n(h[i * 2 + 1]);
        if (hi < 0 || lo < 0)
            return false;
        b[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}
std::string Esc(const std::string& s)
{
    std::string o;
    for (char c : s)
    {
        if (c == '|' || c == '\\' || c == '\n')
        {
            o.push_back('\\');
            o.push_back(c == '\n' ? 'n' : c);
        }
        else
            o.push_back(c);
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
        else
            o.push_back(s[i]);
    }
    return o;
}
} // namespace

AuditLog::AuditLog(common::SecureRandomBytesProvider random_bytes_provider)
    : random_bytes_provider_(random_bytes_provider)
{
}

void AuditLog::SetObserver(Observer observer)
{
    std::shared_ptr<const Observer> shared_observer;
    if (observer)
        shared_observer = std::make_shared<const Observer>(std::move(observer));
    std::lock_guard lock(mutex_);
    observer_ = std::move(shared_observer);
}

void AuditLog::NotifyObserver(
    const std::shared_ptr<const Observer>& observer,
    AuditOperation operation,
    AuditError error) noexcept
{
    if (!observer || !*observer)
        return;
    try
    {
        (*observer)(operation, error);
    }
    catch (...)
    {
        // Observability is best-effort and must never change audit outcomes.
    }
}

Result<AuditEntryId> AuditLog::NewId() const
{
    Result<AuditEntryId> result;
    if (!common::FillSecureRandomBytes(result.value.bytes, random_bytes_provider_))
        result.error = AuditError::EntropyUnavailable;
    return result;
}

std::uint64_t AuditLog::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

AuditError AuditLog::Open(const std::filesystem::path& directory)
{
    std::shared_ptr<const Observer> observer;
    AuditError result = AuditError::Ok;
    {
        std::lock_guard lock(mutex_);
        open_ = false;
        directory_ = directory;
        std::error_code ec;
        std::filesystem::create_directories(directory_, ec);
        if (ec)
            result = AuditError::StorageFailure;
        if (result == AuditError::Ok)
        {
            std::filesystem::permissions(
                directory_, std::filesystem::perms::owner_all,
                std::filesystem::perm_options::replace, ec);
            if (ec)
                result = AuditError::StorageFailure;
        }
        if (result == AuditError::Ok)
        {
            result = Load();
            if (result != AuditError::Ok)
                entries_.clear();
        }
        if (result == AuditError::Ok && !VerifyChainUnlocked())
        {
            entries_.clear();
            result = AuditError::IntegrityFailure;
        }
        if (result == AuditError::Ok)
        {
            for (const auto& path : {directory_ / "audit.dat", directory_ / "audit.chain"})
            {
                if (std::filesystem::exists(path, ec))
                {
                    if (ec || !RestrictFile(path))
                    {
                        result = AuditError::StorageFailure;
                        break;
                    }
                }
                else if (ec)
                {
                    result = AuditError::StorageFailure;
                    break;
                }
            }
        }
        open_ = result == AuditError::Ok;
        observer = observer_;
    }
    NotifyObserver(observer, AuditOperation::Open, result);
    return result;
}

void AuditLog::Close() noexcept
{
    std::lock_guard lock(mutex_);
    open_ = false;
}

AuditError AuditLog::Load()
{
    entries_.clear();
    const auto path = directory_ / "audit.dat";
    if (!std::filesystem::exists(path))
        return AuditError::Ok;
    std::ifstream in(path);
    if (!in)
        return AuditError::StorageFailure;
    std::string line;
    while (std::getline(in, line))
    {
        if (line.empty())
            return AuditError::IntegrityFailure;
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
            else
                cur.push_back(line[i]);
        }
        p.push_back(cur);
        if (p.size() != 7)
            return AuditError::IntegrityFailure;
        AuditEntry e;
        if (!Unhex(p[0], e.id.bytes) || p[1].empty() ||
            !Unhex(p[4], e.actor.bytes))
            return AuditError::IntegrityFailure;
        try
        {
            std::size_t consumed = 0;
            e.unix_seconds = std::stoull(p[1], &consumed);
            if (consumed != p[1].size())
                return AuditError::IntegrityFailure;
        }
        catch (...)
        {
            return AuditError::IntegrityFailure;
        }
        e.category = Unesc(p[2]);
        e.action = Unesc(p[3]);
        e.subject = Unesc(p[5]);
        e.detail = Unesc(p[6]);
        if (e.category.empty() || e.action.empty())
            return AuditError::IntegrityFailure;
        entries_.push_back(std::move(e));
    }
    return in.bad() ? AuditError::StorageFailure : AuditError::Ok;
}

namespace {
std::string FnvHex(const std::string& s)
{
    std::uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s)
    {
        h ^= c;
        h *= 1099511628211ull;
    }
    static constexpr char k[] = "0123456789abcdef";
    std::string o(16, '0');
    for (int i = 15; i >= 0; --i)
    {
        o[i] = k[h & 0xF];
        h >>= 4;
    }
    return o;
}

std::string Sha256Hex(const std::string& value)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &digest_size,
            EVP_sha256(), nullptr) != 1 || digest_size != 32)
        return {};
    static constexpr char k[] = "0123456789abcdef";
    std::string out(64, '0');
    for (std::size_t i = 0; i < 32; ++i)
    {
        out[i * 2] = k[(digest[i] >> 4) & 0xF];
        out[i * 2 + 1] = k[digest[i] & 0xF];
    }
    return out;
}

bool SyncFile(const std::filesystem::path& path)
{
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return false;
    const bool synced = ::fsync(fd) == 0;
    const int close_result = ::close(fd);
    return synced && close_result == 0;
}

bool RestrictFile(const std::filesystem::path& path)
{
    std::error_code ec;
    std::filesystem::permissions(path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, ec);
    return !ec;
}
} // namespace

AuditError AuditLog::AppendLine(const AuditEntry& e) const
{
    std::string line = Hex(e.id.bytes) + "|" + std::to_string(e.unix_seconds) + "|" +
                       Esc(e.category) + "|" + Esc(e.action) + "|" + Hex(e.actor.bytes) +
                       "|" + Esc(e.subject) + "|" + Esc(e.detail);
    std::string prev = "genesis";
    const auto chain_path = directory_ / "audit.chain";
    if (std::filesystem::exists(chain_path))
    {
        std::ifstream chain_in(chain_path);
        if (!chain_in)
            return AuditError::StorageFailure;
        std::string last;
        while (std::getline(chain_in, last))
        {
            if (last.empty())
                return AuditError::IntegrityFailure;
            const auto bar = last.find('|');
            if (bar == std::string::npos || last.find('|', bar + 1) != std::string::npos)
                return AuditError::IntegrityFailure;
            prev = last.substr(bar + 1);
        }
        if (chain_in.bad())
            return AuditError::StorageFailure;
    }
    const std::string entry_hash = Sha256Hex(prev + "|" + line);
    if (entry_hash.empty())
        return AuditError::StorageFailure;

    // Write the entry first. If the process stops before the chain append,
    // the next Open detects the count mismatch and refuses to extend the log.
    {
        std::ofstream out(directory_ / "audit.dat", std::ios::app);
        if (!out)
            return AuditError::StorageFailure;
        out << line << '\n';
        out.flush();
        if (!out.good())
            return AuditError::StorageFailure;
    }
    const auto data_path = directory_ / "audit.dat";
    if (!RestrictFile(data_path) || !SyncFile(data_path))
        return AuditError::StorageFailure;
    {
        std::ofstream chain_out(chain_path, std::ios::app);
        if (!chain_out)
            return AuditError::StorageFailure;
        chain_out << prev << '|' << entry_hash << '\n';
        chain_out.flush();
        if (!chain_out.good())
            return AuditError::StorageFailure;
    }
    if (!RestrictFile(chain_path) || !SyncFile(chain_path))
        return AuditError::StorageFailure;
    return AuditError::Ok;
}

bool AuditLog::VerifyChainUnlocked() const
{
    const auto data_path = directory_ / "audit.dat";
    const auto chain_path = directory_ / "audit.chain";
    const bool data_exists = std::filesystem::exists(data_path);
    const bool chain_exists = std::filesystem::exists(chain_path);
    if (!data_exists && !chain_exists)
        return true;
    if (data_exists != chain_exists)
    {
        // A truly empty data file and a missing chain are a valid empty log.
        if (data_exists && !chain_exists)
        {
            std::error_code ec;
            return std::filesystem::file_size(data_path, ec) == 0 && !ec;
        }
        return false;
    }

    std::ifstream data(data_path);
    std::ifstream chain(chain_path);
    if (!data || !chain)
        return false;
    std::string prev = "genesis";
    std::string line;
    std::string chain_line;
    while (std::getline(data, line))
    {
        if (line.empty() || !std::getline(chain, chain_line) || chain_line.empty())
            return false;
        const auto bar = chain_line.find('|');
        if (bar == std::string::npos || chain_line.find('|', bar + 1) != std::string::npos)
            return false;
        const std::string recorded_prev = chain_line.substr(0, bar);
        const std::string recorded_hash = chain_line.substr(bar + 1);
        if (recorded_prev != prev)
            return false;
        std::string expected;
        if (recorded_hash.size() == 16)
            expected = FnvHex(prev + "|" + line); // legacy chain compatibility
        else if (recorded_hash.size() == 64)
            expected = Sha256Hex(prev + "|" + line);
        else
            return false;
        if (expected.empty() || expected != recorded_hash)
            return false;
        prev = recorded_hash;
    }
    if (data.bad())
        return false;
    // The chain must contain exactly one record per data line. Extra records
    // are corruption too; silently ignoring them would hide truncation/replay.
    while (std::getline(chain, chain_line))
        if (!chain_line.empty())
            return false;
    return !chain.bad();
}

Result<bool> AuditLog::VerifyChain() const
{
    Result<bool> result;
    std::shared_ptr<const Observer> observer;
    {
        std::lock_guard lock(mutex_);
        result.value = VerifyChainUnlocked();
        observer = observer_;
    }
    NotifyObserver(observer, AuditOperation::VerifyChain,
        result.value ? AuditError::Ok : AuditError::IntegrityFailure);
    return result;
}

Result<std::string> AuditLog::ChainTip() const
{
    std::lock_guard lock(mutex_);
    Result<std::string> result;
    if (!VerifyChainUnlocked())
    {
        result.error = AuditError::IntegrityFailure;
        return result;
    }
    std::ifstream chain(directory_ / "audit.chain");
    std::string last, line;
    while (std::getline(chain, line))
        if (!line.empty())
            last = line;
    if (last.empty())
        result.value = "genesis";
    else
    {
        const auto bar = last.find('|');
        result.value = bar == std::string::npos ? last : last.substr(bar + 1);
    }
    return result;
}

Result<AuditEntryId> AuditLog::Append(const AuditEntry& entry)
{
    Result<AuditEntryId> result;
    std::shared_ptr<const Observer> observer;
    {
        std::lock_guard lock(mutex_);
        if (!open_ || entry.category.empty() || entry.action.empty())
        {
            result.error = AuditError::InvalidArgument;
        }
        else if (!VerifyChainUnlocked())
        {
            result.error = AuditError::IntegrityFailure;
        }
        else
        {
            AuditEntry e = entry;
            bool nil = true;
            for (auto b : e.id.bytes)
                if (b)
                {
                    nil = false;
                    break;
                }
            if (nil)
            {
                auto generated_id = NewId();
                if (!generated_id.Ok())
                    result.error = generated_id.error;
                else
                    e.id = generated_id.value;
            }
            if (result.error == AuditError::Ok)
            {
                if (e.unix_seconds == 0)
                    e.unix_seconds = Now();
                result.error = AppendLine(e);
                if (result.error == AuditError::Ok)
                {
                    entries_.push_back(e);
                    result.value = e.id;
                }
            }
        }
        observer = observer_;
    }
    NotifyObserver(observer, AuditOperation::Append, result.error);
    return result;
}

Result<std::vector<AuditEntry>> AuditLog::List(std::size_t limit) const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<AuditEntry>> result;
    const std::size_t n = entries_.size();
    const std::size_t start = n > limit ? n - limit : 0;
    for (std::size_t i = start; i < n; ++i)
        result.value.push_back(entries_[i]);
    return result;
}

Result<std::vector<AuditEntry>> AuditLog::ListByCategory(
    const std::string& category,
    std::size_t limit) const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<AuditEntry>> result;
    for (auto it = entries_.rbegin();
         it != entries_.rend() && result.value.size() < limit;
         ++it)
    {
        if (it->category == category)
            result.value.push_back(*it);
    }
    return result;
}

} // namespace sovereign::audit
