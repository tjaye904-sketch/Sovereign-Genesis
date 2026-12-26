#pragma once

#include "../identity/identity_types.hpp"

#include <cstdint>

namespace sovereign::presence
{

enum class OwnerFacePresenceBlockReason : std::uint8_t
{
    None = 0,
    InvalidContext = 1,
    SessionInactive = 2,
    WrongPrincipal = 3,
    WrongMethod = 4,
    MissingCredentialEvidence = 5,
    VerificationExpired = 6
};

struct OwnerFacePresenceDecision
{
    bool allowed{false};
    OwnerFacePresenceBlockReason reason{OwnerFacePresenceBlockReason::InvalidContext};
    std::uint64_t expires_at_unix_seconds{0};
};

// A presence lease is derived only from a currently valid Core-issued face
// session for the canonical active Owner principal. It grants no authority.
[[nodiscard]] OwnerFacePresenceDecision EvaluateOwnerFacePresenceSession(
    const sovereign::identity::Session& session,
    const sovereign::identity::Principal& owner,
    std::uint64_t now_unix_seconds) noexcept;

} // namespace sovereign::presence
