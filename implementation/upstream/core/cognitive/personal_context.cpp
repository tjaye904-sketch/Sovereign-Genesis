#include "personal_context.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <limits>
#include <unordered_set>

namespace sovereign::cognitive
{
namespace
{
constexpr char kFileName[] = "personal_context.dat";
constexpr char kFileHeader[] = "SOVEREIGN_PERSONAL_CONTEXT_V1";
constexpr char kManualSource[] = "manual_self_report";
constexpr char kConsentBasis[] = "owner_manual_self_report";

bool IsValidCategory(PersonalContextCategory category)
{
    return static_cast<unsigned int>(category) <=
        static_cast<unsigned int>(PersonalContextCategory::Health);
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

bool SplitFields(const std::string& line, std::array<std::string, 9>& fields)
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

bool ParseUnsigned(const std::string& text, std::uint64_t& value)
{
    if (text.empty())
        return false;
    try
    {
        std::size_t parsed = 0;
        value = std::stoull(text, &parsed);
        return parsed == text.size();
    }
    catch (...)
    {
        return false;
    }
}

bool IsValidId(const std::string& id)
{
    if (id.size() != 32)
        return false;
    std::string decoded;
    return HexDecode(id, decoded) && decoded.size() == 16;
}
} // namespace

PersonalContextStore::PersonalContextStore(common::SecureRandomBytesProvider provider)
    : random_bytes_provider_(provider)
{
}

PersonalContextResult<std::string> PersonalContextStore::NewId() const
{
    PersonalContextResult<std::string> result;
    static constexpr char kHex[] = "0123456789abcdef";
    std::array<std::uint8_t, 16> bytes{};
    if (!common::FillSecureRandomBytes(bytes, random_bytes_provider_))
    {
        result.error = PersonalContextError::EntropyUnavailable;
        return result;
    }
    result.value.reserve(bytes.size() * 2);
    for (const auto byte : bytes)
    {
        result.value.push_back(kHex[byte >> 4]);
        result.value.push_back(kHex[byte & 0x0F]);
    }
    return result;
}

std::uint64_t PersonalContextStore::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

PersonalContextError PersonalContextStore::Open(const std::filesystem::path& directory)
{
    std::lock_guard lock(mutex_);
    if (directory.empty())
        return PersonalContextError::InvalidArgument;

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
        return PersonalContextError::StorageFailure;

    directory_ = directory;
    entries_.clear();
    const auto file = directory_ / kFileName;
    if (std::filesystem::exists(file, ec))
    {
        if (ec)
            return PersonalContextError::StorageFailure;
        open_ = true;
        if (!LoadLocked())
        {
            open_ = false;
            entries_.clear();
            return PersonalContextError::StorageFailure;
        }
        return PersonalContextError::Ok;
    }
    if (ec)
        return PersonalContextError::StorageFailure;

    open_ = true;
    if (!SaveLocked())
    {
        open_ = false;
        return PersonalContextError::StorageFailure;
    }
    return PersonalContextError::Ok;
}

PersonalContextResult<PersonalContextEntry> PersonalContextStore::SetManual(
    PersonalContextCategory category,
    const std::string& key,
    const std::string& value,
    const std::string& owner)
{
    PersonalContextResult<PersonalContextEntry> result;
    if (!IsValidCategory(category) || key.empty() || owner.empty())
    {
        result.error = PersonalContextError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = PersonalContextError::NotOpen;
        return result;
    }

    auto previous = entries_;
    auto found = entries_.end();
    for (auto it = entries_.begin(); it != entries_.end(); ++it)
    {
        if (!it->deleted && it->owner == owner && it->category == category && it->key == key)
        {
            found = it;
            break;
        }
    }

    if (found == entries_.end())
    {
        auto generated_id = NewId();
        if (!generated_id.Ok())
        {
            result.error = generated_id.error;
            return result;
        }
        PersonalContextEntry entry;
        entry.id = std::move(generated_id.value);
        entry.category = category;
        entry.key = key;
        entry.value = value;
        entry.source = kManualSource;
        entry.owner = owner;
        entry.updated_unix_seconds = Now();
        entry.consent_basis = kConsentBasis;
        entries_.push_back(std::move(entry));
        result.value = entries_.back();
    }
    else
    {
        found->value = value;
        found->updated_unix_seconds = Now();
        found->source = kManualSource;
        found->consent_basis = kConsentBasis;
        result.value = *found;
    }

    if (!SaveLocked())
    {
        entries_ = std::move(previous);
        result.error = PersonalContextError::StorageFailure;
    }
    return result;
}

PersonalContextResult<PersonalContextEntry> PersonalContextStore::Get(
    const std::string& id,
    const std::string& owner) const
{
    PersonalContextResult<PersonalContextEntry> result;
    if (id.empty() || owner.empty())
    {
        result.error = PersonalContextError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = PersonalContextError::NotOpen;
        return result;
    }

    for (const auto& entry : entries_)
    {
        if (entry.id == id && entry.owner == owner && !entry.deleted)
        {
            result.value = entry;
            return result;
        }
    }
    result.error = PersonalContextError::NotFound;
    return result;
}

PersonalContextResult<std::vector<PersonalContextEntry>> PersonalContextStore::List(
    const std::string& owner) const
{
    PersonalContextResult<std::vector<PersonalContextEntry>> result;
    if (owner.empty())
    {
        result.error = PersonalContextError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = PersonalContextError::NotOpen;
        return result;
    }

    for (const auto& entry : entries_)
    {
        if (entry.owner == owner && !entry.deleted)
            result.value.push_back(entry);
    }
    return result;
}

PersonalContextResult<std::vector<PersonalContextEntry>> PersonalContextStore::ExportOwner(
    const std::string& owner) const
{
    return List(owner);
}

PersonalContextResult<void> PersonalContextStore::DeleteEntry(
    const std::string& owner,
    const std::string& id)
{
    PersonalContextResult<void> result;
    if (id.empty() || owner.empty())
    {
        result.error = PersonalContextError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = PersonalContextError::NotOpen;
        return result;
    }

    auto found = std::find_if(
        entries_.begin(),
        entries_.end(),
        [&](const auto& entry) {
            return entry.id == id && entry.owner == owner && !entry.deleted;
        });
    if (found == entries_.end())
    {
        result.error = PersonalContextError::NotFound;
        return result;
    }

    auto previous = entries_;
    found->deleted = true;
    found->updated_unix_seconds = Now();
    if (!SaveLocked())
    {
        entries_ = std::move(previous);
        result.error = PersonalContextError::StorageFailure;
    }
    return result;
}

PersonalContextResult<void> PersonalContextStore::Delete(
    const std::string& id,
    const std::string& owner)
{
    return DeleteEntry(owner, id);
}

PersonalContextResult<std::uint32_t> PersonalContextStore::PurgeOwner(
    const std::string& owner)
{
    PersonalContextResult<std::uint32_t> result;
    if (owner.empty())
    {
        result.error = PersonalContextError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = PersonalContextError::NotOpen;
        return result;
    }

    auto previous = entries_;
    const auto new_end = std::remove_if(
        entries_.begin(),
        entries_.end(),
        [&](const auto& entry) {
            if (entry.owner != owner)
                return false;
            if (result.value != std::numeric_limits<std::uint32_t>::max())
                ++result.value;
            return true;
        });
    entries_.erase(new_end, entries_.end());

    if (!SaveLocked())
    {
        entries_ = std::move(previous);
        result.value = 0;
        result.error = PersonalContextError::StorageFailure;
    }
    return result;
}

PersonalContextResult<std::uint32_t> PersonalContextStore::RevokeOwner(
    const std::string& owner)
{
    PersonalContextResult<std::uint32_t> result;
    if (owner.empty())
    {
        result.error = PersonalContextError::InvalidArgument;
        return result;
    }

    std::lock_guard lock(mutex_);
    if (!open_)
    {
        result.error = PersonalContextError::NotOpen;
        return result;
    }

    auto previous = entries_;
    const auto now = Now();
    for (auto& entry : entries_)
    {
        if (entry.owner == owner && !entry.deleted)
        {
            entry.deleted = true;
            entry.updated_unix_seconds = now;
            if (result.value != std::numeric_limits<std::uint32_t>::max())
                ++result.value;
        }
    }

    if (result.value != 0 && !SaveLocked())
    {
        entries_ = std::move(previous);
        result.value = 0;
        result.error = PersonalContextError::StorageFailure;
    }
    return result;
}

PersonalContextError PersonalContextStore::Save() const
{
    std::lock_guard lock(mutex_);
    if (!open_)
        return PersonalContextError::NotOpen;
    return SaveLocked() ? PersonalContextError::Ok : PersonalContextError::StorageFailure;
}

bool PersonalContextStore::LoadLocked()
{
    std::ifstream input(directory_ / kFileName, std::ios::binary);
    if (!input)
        return false;

    std::string line;
    if (!std::getline(input, line))
        return false;
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    if (line != kFileHeader)
        return false;

    std::vector<PersonalContextEntry> loaded;
    std::unordered_set<std::string> ids;
    while (std::getline(input, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;

        std::array<std::string, 9> fields;
        if (!SplitFields(line, fields))
            return false;

        std::uint64_t category_value = 0;
        std::uint64_t updated = 0;
        std::uint64_t deleted = 0;
        PersonalContextEntry entry;
        if (!IsValidId(fields[0]) ||
            !ParseUnsigned(fields[1], category_value) ||
            category_value > static_cast<std::uint64_t>(PersonalContextCategory::Health) ||
            !HexDecode(fields[2], entry.key) ||
            !HexDecode(fields[3], entry.value) ||
            !HexDecode(fields[4], entry.source) ||
            !HexDecode(fields[5], entry.owner) ||
            !ParseUnsigned(fields[6], updated) ||
            !HexDecode(fields[7], entry.consent_basis) ||
            !ParseUnsigned(fields[8], deleted) || deleted > 1)
        {
            return false;
        }
        if (entry.key.empty() || entry.owner.empty() ||
            entry.source != kManualSource || entry.consent_basis != kConsentBasis ||
            !ids.insert(fields[0]).second)
        {
            return false;
        }

        entry.id = fields[0];
        entry.category = static_cast<PersonalContextCategory>(category_value);
        entry.updated_unix_seconds = updated;
        entry.deleted = deleted != 0;
        loaded.push_back(std::move(entry));
    }
    if (input.bad())
        return false;

    entries_ = std::move(loaded);
    return true;
}

bool PersonalContextStore::SaveLocked() const
{
    std::ofstream output(directory_ / kFileName, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;

    output << kFileHeader << '\n';
    for (const auto& entry : entries_)
    {
        output << entry.id << '|'
               << static_cast<unsigned int>(entry.category) << '|'
               << HexEncode(entry.key) << '|'
               << HexEncode(entry.value) << '|'
               << HexEncode(kManualSource) << '|'
               << HexEncode(entry.owner) << '|'
               << entry.updated_unix_seconds << '|'
               << HexEncode(kConsentBasis) << '|'
               << (entry.deleted ? 1 : 0) << '\n';
    }
    output.flush();
    if (!output)
        return false;
    output.close();
    return !output.fail();
}

} // namespace sovereign::cognitive
