#pragma once

#include "workspace_runtime_provider.hpp"
#include "provider_persistence.hpp"
#include "../audit/audit_log.hpp"

namespace sovereign::workspace_runtime
{

struct ProviderSessionResult
{
    RuntimeProviderError error{RuntimeProviderError::Unavailable};
    ProviderSession session;
    [[nodiscard]] bool Ok() const noexcept { return error == RuntimeProviderError::Ok; }
};

class ProviderSessionAuthority
{
public:
    explicit ProviderSessionAuthority(audit::AuditLog& audit_log) : audit_log_(audit_log) {}

    ProviderSessionResult Establish(
        WorkspaceRuntimeProvider& provider,
        const ProviderDescriptor& trusted_descriptor,
        const std::string& core_host_id,
        ProviderTrustRegistry& trust_registry,
        std::uint64_t now_unix,
        std::uint64_t session_ttl_seconds,
        ReceiptVerificationPolicy verification_policy = {});

private:
    RuntimeProviderError AppendAudit(
        const char* action,
        const std::string& provider_id,
        const std::string& key_id,
        const std::string& detail);

    audit::AuditLog& audit_log_;
};

} // namespace sovereign::workspace_runtime
