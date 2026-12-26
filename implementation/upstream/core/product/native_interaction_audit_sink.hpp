#pragma once

#include "audit_log.hpp"
#include "native_interaction.hpp"

namespace sovereign::product
{

// Adapts the host-independent interaction audit contract to the append-only
// local audit chain. Raw objectives and prompts are never written.
class AuditLogInteractionSink final : public cognitive::InteractionAuditSink
{
public:
    explicit AuditLogInteractionSink(audit::AuditLog& audit_log);

    bool Append(const cognitive::InteractionAuditEvent& event) override;

private:
    audit::AuditLog& audit_log_;
};

} // namespace sovereign::product
