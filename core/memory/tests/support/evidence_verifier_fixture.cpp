#include "evidence_verifier_fixture.hpp"
#include <utility>

namespace sovereign::memory::testing {
EvidenceVerification EvidenceVerifierFixture::validated(
    EvidenceRef evidence, EvidenceValidation validation, std::string method, Timestamp verified_at) {
    return EvidenceVerification(std::move(evidence), validation, std::move(method), verified_at);
}
} // namespace sovereign::memory::testing
