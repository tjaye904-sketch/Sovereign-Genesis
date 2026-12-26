#pragma once

#include "cognitive_types.hpp"
#include "memory_engine.hpp"

#include <string>

namespace sovereign::cognitive
{

class ReflectionEngine
{
public:
    explicit ReflectionEngine(
        sovereign::memory::MemoryEngine* memory = nullptr,
        common::SecureRandomBytesProvider provider = nullptr);

    Result<ReflectionNote> Reflect(
        const PrincipalId& author,
        const std::string& subject,
        const std::string& body);

private:
    static std::string NormalizeText(const std::string& value);
    Result<AnalysisId> NewId() const;
    static std::uint64_t NowUnixSeconds();

    sovereign::memory::MemoryEngine* memory_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
};

} // namespace sovereign::cognitive
