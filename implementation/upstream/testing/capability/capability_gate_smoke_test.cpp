#include "capability_gate.hpp"
#include "capability_registry.hpp"
#include <filesystem>
#include <iostream>
#define REQUIRE(c) do { if (!(c)) { std::cerr << "REQUIRE failed: " #c "\n"; return 1; } } while (0)

int main()
{
    namespace fs = std::filesystem;
    auto root = fs::temp_directory_path() / "sov-cap-gate";
    fs::remove_all(root);
    sovereign::capability::CapabilityRegistry reg;
    REQUIRE(reg.Open(root) == sovereign::capability::CapabilityError::Ok);
    (void)reg.SeedDefaults();

    sovereign::capability::CapabilityGate gate(reg);

    // L3.1 / L3.4 mapping
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("execute")
            == "host.execute");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("purpose-run")
            == "host.purpose");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("browser_open")
            == "host.computer_use");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("app_open")
            == "host.sys");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("speak")
            == "host.voice");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("microphone")
            == "host.microphone");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("ambient_voice")
            == "host.microphone");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("wake_word")
            == "host.microphone");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("camera")
            == "host.camera");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("owner_presence")
            == "host.camera");
    auto microphone_default = reg.Get("host.microphone");
    REQUIRE(microphone_default.Ok() && !microphone_default.value.enabled);
    REQUIRE(microphone_default.value.lock_state ==
            sovereign::capability::CapabilityLockState::Locked);
    REQUIRE(!gate.RequireForAction("microphone").allowed);
    auto camera_default = reg.Get("host.camera");
    REQUIRE(camera_default.Ok() && !camera_default.value.enabled);
    REQUIRE(camera_default.value.lock_state ==
            sovereign::capability::CapabilityLockState::Locked);
    REQUIRE(!gate.RequireForAction("camera").allowed);

    // Execution and provisioning are explicit owner-controlled capabilities.
    auto execute_default = reg.Get("host.execute");
    REQUIRE(execute_default.Ok());
    REQUIRE(!execute_default.value.enabled);
    REQUIRE(execute_default.value.lock_state ==
            sovereign::capability::CapabilityLockState::Locked);
    auto execute_denied = gate.RequireForAction("execute");
    REQUIRE(!execute_denied.allowed);
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("provision")
            == "host.provision");
    auto provision_denied = gate.RequireForAction("provision");
    REQUIRE(!provision_denied.allowed);
    REQUIRE(gate.Require("workspace.runtime.inspect").allowed);
    REQUIRE(!gate.Require("workspace.runtime.manage").allowed);
    REQUIRE(!gate.Require("workspace.runtime.execute").allowed);
    REQUIRE(!gate.Require("workspace.runtime.trust").allowed);
    REQUIRE(!gate.Require("infrastructure.adapter.trust").allowed);
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction(
        "sovereign.adapter.trust.pin") == "infrastructure.adapter.trust");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction(
        "sovereign.adapter.trust.revoke") == "infrastructure.adapter.trust");
    REQUIRE(!gate.Require("workspace.runtime.activate").allowed);
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction(
        "workspace.runtime.provider.activate") == "workspace.runtime.activate");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction(
        "workspace.runtime.provider.trust") == "workspace.runtime.trust");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("workspace.runtime.inspect")
            == "workspace.runtime.inspect");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("workspace.runtime.provision")
            == "workspace.runtime.manage");
    REQUIRE(sovereign::capability::CapabilityGate::CapabilityForAction("workspace.runtime.execute")
            == "workspace.runtime.execute");

    // A direct registry unlock is the low-level owner-approved transition;
    // CLI callers additionally require a verified Governance decision.
    REQUIRE(reg.SetLockState("host.execute",
                             sovereign::capability::CapabilityLockState::Unlocked).Ok());
    REQUIRE(reg.SetEnabled("host.execute", true).Ok());
    auto allow = gate.RequireForAction("execute");
    REQUIRE(allow.allowed);
    REQUIRE(reg.SetEnabled("host.execute", false).Ok());
    auto deny = gate.RequireForAction("execute");
    REQUIRE(!deny.allowed);

    // Unknown capability
    auto missing = gate.Require("does.not.exist.capability");
    REQUIRE(missing.allowed == false);

    sovereign::capability::Capability locked;
    locked.id = "ops.gate_locked";
    locked.enabled = true;
    locked.source = "test";
    REQUIRE(reg.Register(locked).Ok());
    auto locked_decision = gate.Require(locked.id);
    REQUIRE(!locked_decision.allowed);
    REQUIRE(locked_decision.reason.find("locked") != std::string::npos);

    REQUIRE(reg.SetLockState(locked.id,
                             sovereign::capability::CapabilityLockState::Unlocked).Ok());
    REQUIRE(reg.SetEnabled(locked.id, true).Ok());
    sovereign::capability::CapabilityEventEnvelope denied_envelope;
    denied_envelope.event_id = "event-denied";
    denied_envelope.correlation_id = "correlation-denied";
    denied_envelope.capability_id = locked.id;
    denied_envelope.action = "test-action";
    denied_envelope.consent_state = sovereign::capability::EventConsentState::Denied;
    denied_envelope.lock_state = sovereign::capability::CapabilityLockState::Unlocked;
    auto consent_denied = gate.RequireEnvelope(denied_envelope);
    REQUIRE(!consent_denied.allowed);
    REQUIRE(denied_envelope.reason.find("consent denied") != std::string::npos);

    sovereign::capability::CapabilityEventEnvelope valid_envelope;
    valid_envelope.event_id = "event-allowed";
    valid_envelope.correlation_id = "correlation-allowed";
    valid_envelope.capability_id = locked.id;
    valid_envelope.action = "test-action";
    valid_envelope.consent_state = sovereign::capability::EventConsentState::Granted;
    valid_envelope.lock_state = sovereign::capability::CapabilityLockState::Unlocked;
    auto envelope_allowed = gate.RequireEnvelope(valid_envelope);
    REQUIRE(envelope_allowed.allowed);
    REQUIRE(valid_envelope.allowed);

    fs::remove_all(root);
    std::cout << "capability_gate_smoke_test: OK (L3.1-L3.5 core)\n";
    return 0;
}
