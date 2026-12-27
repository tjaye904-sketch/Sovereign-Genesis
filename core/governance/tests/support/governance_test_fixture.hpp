#pragma once
#ifndef SOVEREIGN_GOVERNANCE_TESTING
#error "Test-only authority fixture must not be included in production targets"
#endif
#include "sovereign/governance.hpp"

namespace sovereign::governance::testing {

// Test-only issuer. This is not linked into production targets and is not an authenticator.
class AuthorityFixture final {
public:
    [[nodiscard]] static AuthenticatedSession session(
        PrincipalId principal, SessionId id, AuthenticationStrength strength,
        Timestamp issued_at, Timestamp expires_at, std::string channel = "test-local");

    [[nodiscard]] static ConsentGrant consent(
        ConsentId id, PrincipalId principal, SessionId session, ResourceRef resource,
        PurposeId purpose, Scope scope, Timestamp issued_at, Timestamp expires_at);

    [[nodiscard]] static OwnerApproval approval(
        ApprovalId id, PrincipalId approver, SessionId session,
        AuthorizationRequest request, Timestamp issued_at, Timestamp expires_at,
        std::string nonce = "test-nonce");
};

} // namespace sovereign::governance::testing
