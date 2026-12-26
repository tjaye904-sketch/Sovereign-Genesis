#pragma once

#include "secure_random.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace sovereign::cognitive
{

enum class PersonalContextCategory : std::uint8_t
{
    Preferences = 0,
    Routines,
    Goals,
    Projects,
    Health
};

struct PersonalContextEntry
{
    std::string id;
    PersonalContextCategory category{PersonalContextCategory::Preferences};
    std::string key;
    std::string value;
    std::string source{"manual_self_report"};
    std::string owner;
    std::uint64_t updated_unix_seconds{0};
    std::string consent_basis;
    bool deleted{false};
};

enum class PersonalContextError : std::uint8_t
{
    Ok = 0,
    InvalidArgument,
    NotFound,
    NotOpen,
    StorageFailure,
    EntropyUnavailable
};

template <typename T>
struct PersonalContextResult
{
    PersonalContextError error{PersonalContextError::Ok};
    T value{};

    [[nodiscard]] bool Ok() const noexcept
    {
        return error == PersonalContextError::Ok;
    }
};

template <>
struct PersonalContextResult<void>
{
    PersonalContextError error{PersonalContextError::Ok};

    [[nodiscard]] bool Ok() const noexcept
    {
        return error == PersonalContextError::Ok;
    }
};

class PersonalContextStore
{
public:
    explicit PersonalContextStore(common::SecureRandomBytesProvider provider = nullptr);
    PersonalContextError Open(const std::filesystem::path& directory);

    PersonalContextResult<PersonalContextEntry> SetManual(
        PersonalContextCategory category,
        const std::string& key,
        const std::string& value,
        const std::string& owner);

    PersonalContextResult<PersonalContextEntry> Get(
        const std::string& id,
        const std::string& owner) const;

    PersonalContextResult<std::vector<PersonalContextEntry>> List(
        const std::string& owner) const;

    PersonalContextResult<std::vector<PersonalContextEntry>> ExportOwner(
        const std::string& owner) const;

    PersonalContextResult<void> DeleteEntry(
        const std::string& owner,
        const std::string& id);

    PersonalContextResult<void> Delete(
        const std::string& id,
        const std::string& owner);

    PersonalContextResult<std::uint32_t> PurgeOwner(const std::string& owner);
    PersonalContextResult<std::uint32_t> RevokeOwner(const std::string& owner);
    PersonalContextError Save() const;

private:
    PersonalContextResult<std::string> NewId() const;
    static std::uint64_t Now();
    bool LoadLocked();
    bool SaveLocked() const;

    mutable std::mutex mutex_;
    bool open_{false};
    std::filesystem::path directory_;
    std::vector<PersonalContextEntry> entries_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
};

} // namespace sovereign::cognitive
