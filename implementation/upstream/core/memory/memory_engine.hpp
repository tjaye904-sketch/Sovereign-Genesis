#pragma once

#include "memory_types.hpp"
#include "secure_random.hpp"
#include "memory_facets.hpp"

#include <filesystem>
#include <mutex>
#include <vector>

namespace sovereign::memory
{

class MemoryEngine
{
public:
    explicit MemoryEngine(common::SecureRandomBytesProvider provider = nullptr);
    MemoryError Open(const std::filesystem::path& directory);
    void Close() noexcept;

    Result<RecordId> Append(const MemoryRecord& record);
    Result<MemoryRecord> Get(const RecordId& id) const;
    Result<void> Delete(const RecordId& id);
    Result<std::uint32_t> DeleteByOwner(const std::string& owner);
    Result<std::uint32_t> DeleteByWorkspace(const std::string& workspace);
    Result<std::uint32_t> RevokeConsent(const std::string& consent_basis);
    Result<std::uint32_t> PurgeDeleted();
    Result<std::vector<MemoryRecord>> ListByTag(const std::string& tag) const;
    // L1.2 — memory facets (constitutional / working / decision / …)
    Result<std::vector<MemoryRecord>> ListByFacet(const std::string& facet) const;
    Result<std::vector<FacetCount>> CountByFacet() const;

    Result<std::vector<MemoryRecord>> ListAll() const; // explicit owner/system-wide listing
    Result<std::vector<MemoryRecord>> ListSystemScope() const; // excludes workspace-owned records
    Result<std::vector<MemoryRecord>> Search(
        const std::string& query,
        const std::string& workspace,
        std::size_t max_results = 20) const;

    // Phase V — importance & aging
    Result<void> Touch(const RecordId& id); // bump access
    Result<void> SetImportance(const RecordId& id, double importance);
    Result<std::vector<ScoredRecord>> Ranked(std::size_t limit = 50) const;
    // Remove records with aged score below threshold (does not delete if score ok)
    Result<std::uint32_t> PruneBelow(double min_score);

    static double AgeScore(const MemoryRecord& r, std::uint64_t now_unix);

private:
    MemoryError Load();
    MemoryError Save() const;
    Result<RecordId> NewId() const;
    static std::uint64_t Now();

    mutable std::mutex mutex_;
    bool open_{false};
    std::filesystem::path directory_;
    std::vector<MemoryRecord> records_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
};

} // namespace sovereign::memory
