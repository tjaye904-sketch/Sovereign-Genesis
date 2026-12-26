#include "capability_gate.hpp"

namespace sovereign::capability
{

std::string CapabilityGate::CapabilityForAction(const std::string& action)
{
    // L3.2–L3.5 action → capability map
    if (action == "execute" || action == "executor" || action == "governed_execute")
        return "host.execute";
    if (action == "provision" || action == "node-provision" ||
        action == "workspace-provision")
        return "host.provision";
    if (action == "peer_sync" || action == "peer-export" || action == "peer-import")
        return "sync.peer";
    if (action == "memory_global_read" || action == "memory-list-all")
        return "memory.global_read";
    if (action == "purpose" || action == "purpose-run" || action == "purpose_run")
        return "host.purpose";
    if (action == "computer-use" || action == "browser" || action == "browser_open"
        || action == "cu")
        return "host.computer_use";
    if (action == "sys" || action == "app_open" || action == "desktop")
        return "host.sys";
    if (action == "microphone" || action == "voice_capture" ||
        action == "ambient_voice" || action == "wake_word")
        return "host.microphone";
    if (action == "camera" || action == "visual_presence" ||
        action == "owner_presence")
        return "host.camera";
    if (action == "voice" || action == "speak" || action == "listen")
        return "host.voice";
    if (action == "chat" || action == "model" || action == "plan")
        return "model.chat";
    if (action == "memory" || action == "memory-add")
        return "memory.write";
    if (action.rfind("sovereign.adapter.trust.", 0) == 0)
        return "infrastructure.adapter.trust";
    if (action == "workspace.runtime.inspect" || action == "workspace.runtime.probe")
        return "workspace.runtime.inspect";
    if (action == "workspace.runtime.execute")
        return "workspace.runtime.execute";
    if (action == "workspace.runtime.provider.activate")
        return "workspace.runtime.activate";
    if (action.rfind("workspace.runtime.provider.", 0) == 0)
        return "workspace.runtime.trust";
    if (action.rfind("workspace.runtime.", 0) == 0)
        return "workspace.runtime.manage";
    // Unknown action: deny by requiring a non-seeded id (fail closed on check).
    return "action." + action;
}

GateDecision CapabilityGate::Require(const std::string& capability_id)
{
    GateDecision d;
    d.capability_id = capability_id;
    if (capability_id.empty())
    {
        d.allowed = false;
        d.reason = "empty capability id";
        return d;
    }
    auto r = reg_.Get(capability_id);
    if (!r.Ok())
    {
        d.allowed = false;
        d.reason = "capability not found or registry error: " + capability_id;
        return d;
    }
    d.lock_state = r.value.lock_state;
    if (d.lock_state == CapabilityLockState::Locked)
    {
        d.allowed = false;
        d.reason = "capability locked: " + capability_id;
        return d;
    }
    if (!r.value.enabled)
    {
        d.allowed = false;
        d.reason = "capability disabled: " + capability_id;
        return d;
    }
    d.allowed = true;
    d.reason = "allowed";
    return d;
}

GateDecision CapabilityGate::RequireEnvelope(CapabilityEventEnvelope& envelope)
{
    GateDecision d;
    d.capability_id = envelope.capability_id;
    d.lock_state = envelope.lock_state;
    d.consent_state = envelope.consent_state;

    if (!ValidCapabilityEventEnvelope(envelope))
    {
        d.reason = envelope.consent_state == EventConsentState::Denied
            ? "consent denied"
            : "invalid capability event envelope";
    }
    else if (envelope.lock_state == CapabilityLockState::Locked)
    {
        d.reason = "capability locked: " + envelope.capability_id;
    }
    else
    {
        d = Require(envelope.capability_id);
        d.consent_state = envelope.consent_state;
    }

    envelope.allowed = d.allowed;
    envelope.reason = d.reason;
    envelope.capability_id = d.capability_id;
    return d;
}

GateDecision CapabilityGate::RequireForAction(const std::string& action)
{
    return Require(CapabilityForAction(action));
}

} // namespace sovereign::capability
