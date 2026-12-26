#include "governance_test_fixture.hpp"
#include <utility>

namespace sovereign::governance::testing {

AuthenticatedSession AuthorityFixture::session(
    PrincipalId principal, SessionId id, AuthenticationStrength strength,
    Timestamp issued_at, Timestamp expires_at, std::string channel) {
    AuthenticatedSession result;
    result.principal_ = std::move(principal);
    result.id_ = std::move(id);
    result.strength_ = strength;
    result.issued_at_ = issued_at;
    result.expires_at_ = expires_at;
    result.channel_ = std::move(channel);
    return result;
}

ConsentGrant AuthorityFixture::consent(
    ConsentId id, PrincipalId principal, SessionId session, ResourceRef resource,
    PurposeId purpose, Scope scope, Timestamp issued_at, Timestamp expires_at) {
    ConsentGrant result;
    result.id_ = std::move(id);
    result.principal_ = std::move(principal);
    result.session_ = std::move(session);
    result.resource_ = std::move(resource);
    result.purpose_ = std::move(purpose);
    result.scope_ = std::move(scope);
    result.issued_at_ = issued_at;
    result.expires_at_ = expires_at;
    return result;
}

OwnerApproval AuthorityFixture::approval(
    ApprovalId id, PrincipalId approver, SessionId session,
    AuthorizationRequest request, Timestamp issued_at, Timestamp expires_at,
    std::string nonce) {
    OwnerApproval result;
    result.id_ = std::move(id);
    result.approver_ = std::move(approver);
    result.session_ = std::move(session);
    result.request_ = std::move(request);
    result.issued_at_ = issued_at;
    result.expires_at_ = expires_at;
    result.nonce_ = std::move(nonce);
    return result;
}

} // namespace sovereign::governance::testing
