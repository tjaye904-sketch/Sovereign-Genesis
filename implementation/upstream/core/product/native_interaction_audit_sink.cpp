#include "native_interaction_audit_sink.hpp"

#include <string>
#include <utility>

namespace sovereign::product
{
namespace
{

std::string Hex(const std::array<std::uint8_t, 16>& bytes)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const auto byte : bytes)
    {
        result.push_back(digits[(byte >> 4) & 0x0f]);
        result.push_back(digits[byte & 0x0f]);
    }
    return result;
}

std::string EscapeFieldValue(const std::string& value)
{
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(value.size());
    for (const unsigned char ch : value)
    {
        switch (ch)
        {
        case '%':
        case ';':
        case ',':
        case '=':
        case '\\':
        case '\n':
        case '\r':
        case '|':
            encoded.push_back('%');
            encoded.push_back(digits[(ch >> 4) & 0x0f]);
            encoded.push_back(digits[ch & 0x0f]);
            break;
        default:
            encoded.push_back(static_cast<char>(ch));
            break;
        }
    }
    return encoded;
}

void AppendField(std::string& detail, const std::string& name, const std::string& value)
{
    if (value.empty())
        return;
    if (!detail.empty())
        detail.push_back(';');
    detail += name;
    detail.push_back('=');
    detail += EscapeFieldValue(value);
}

} // namespace

AuditLogInteractionSink::AuditLogInteractionSink(audit::AuditLog& audit_log)
    : audit_log_(audit_log)
{
}

bool AuditLogInteractionSink::Append(const cognitive::InteractionAuditEvent& event)
{
    if (event.event_type.empty() || event.event_type.size() > 128
        || event.outcome.size() > 128 || event.detail.size() > 2048
        || event.evidence_refs.size() > 64)
        return false;

    audit::AuditEntry entry;
    entry.unix_seconds = event.occurred_unix_seconds;
    if (event.event_type.rfind("execution.", 0) == 0)
        entry.category = "executor";
    else if (event.event_type.rfind("capabilities.", 0) == 0)
        entry.category = "policy";
    else if (event.event_type.rfind("governance.", 0) == 0)
        entry.category = "governance";
    else
        entry.category = "system";
    entry.action = event.event_type;
    entry.actor = event.actor;
    entry.subject = Hex(event.interaction_id.bytes);

    AppendField(entry.detail, "outcome", event.outcome);
    AppendField(entry.detail, "intent_plan_sha256", event.intent_plan_sha256);
    AppendField(entry.detail, "execution_plan_sha256", event.execution_plan_sha256);
    AppendField(entry.detail, "decision_ref", event.decision_ref);
    AppendField(entry.detail, "detail", event.detail);
    for (std::size_t index = 0; index < event.evidence_refs.size(); ++index)
    {
        const auto& ref = event.evidence_refs[index];
        if (ref.empty() || ref.size() > 512)
            return false;
        AppendField(entry.detail, "evidence_ref_" + std::to_string(index), ref);
    }

    if (entry.detail.size() > 8192)
        return false;

    try
    {
        return audit_log_.Append(entry).Ok();
    }
    catch (...)
    {
        return false;
    }
}

} // namespace sovereign::product
