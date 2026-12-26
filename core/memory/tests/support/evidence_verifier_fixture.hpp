#pragma once
#ifndef SOVEREIGN_MEMORY_TESTING
#error "Test-only evidence verifier fixture must not be included in production targets"
#endif
#include "sovereign/memory.hpp"

namespace sovereign::memory::testing {
class EvidenceVerifierFixture final {
public:
    [[nodiscard]] static EvidenceVerification validated(
        EvidenceRef evidence, EvidenceValidation validation, std::string method, Timestamp verified_at);
};
} // namespace sovereign::memory::testing
