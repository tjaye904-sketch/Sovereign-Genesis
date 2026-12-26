#pragma once

#include "semantic_types.hpp"
#include "secure_random.hpp"

#include <filesystem>
#include <mutex>
#include <vector>

namespace sovereign::semantic
{

class SemanticStore
{
public:
    explicit SemanticStore(common::SecureRandomBytesProvider provider = nullptr);
    SemanticError Open(const std::filesystem::path& directory);
    void Close() noexcept;

    Result<SemanticRecordId> Upsert(const std::string& text,
                                    const std::vector<std::string>& tags,
                                    const std::string& workspace,
                                    const PrincipalId& author = {});
    Result<std::vector<ScoredRecord>> Query(const std::string& query,
                                            const std::string& workspace,
                                            std::size_t top_k = 5) const;
    Result<std::size_t> Size() const;

private:
    SemanticError Load();
    SemanticError Save() const;
    Result<SemanticRecordId> NewId() const;
    static std::uint64_t Now();

    mutable std::mutex mutex_;
    bool open_{false};
    std::filesystem::path directory_;
    std::vector<SemanticRecord> records_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
};

} // namespace sovereign::semantic
