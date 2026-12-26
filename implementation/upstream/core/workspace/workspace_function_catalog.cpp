#include "workspace_function_catalog.hpp"

namespace sovereign::workspace
{

const std::vector<WorkspaceFunctionContract>& WorkspaceFunctionContracts()
{
    using Status = WorkspaceFunctionStatus;
    static const std::vector<WorkspaceFunctionContract> contracts = {
        {"sandbox-propose", "sovereign-cli sandbox-propose", Status::PlanOnly,
         "host.sandbox", "Creates an isolated sandbox proposal; does not apply or execute it.",
         false, false, false, false, false},
        {"evolve", "sovereign-cli evolve", Status::PlanOnly,
         "host.sandbox", "Prepares a governed evolution proposal; no production deployment.",
         false, false, false, true, false},
        {"fleet-dispatch", "sovereign-cli fleet-dispatch", Status::RuntimeUnavailable,
         "host.execute", "Governed node dispatch; requires a real authenticated runtime provider receipt.",
         true, true, true, false, true},
        {"semantic-query", "DomainToolRunner::semantic_query", Status::Implemented,
         "workspace_scope", "Queries semantic records only within the active workspace scope.",
         false, false, false, false, false},
        {"curiosity-probe", "sovereign-cli curiosity-probe", Status::Implemented,
         "workspace_scope", "Performs bounded curiosity probes and records scoped findings.",
         false, false, false, true, false},
        {"memory-facet-add", "sovereign-cli memory-facet-add", Status::Implemented,
         "workspace_scope", "Adds a memory facet with active workspace identity and provenance.",
         false, false, false, false, false},
        {"purpose-run", "sovereign-cli purpose-run", Status::PlanOnly,
         "host.purpose", "Validates a purpose plan and policy; does not execute declared steps.",
         false, true, false, false, false},
        {"agent-add-brief", "sovereign-cli agent-add-brief", Status::Implemented,
         "workspace_scope", "Adds a scheduled agent briefing record; scheduler execution is separately supervised.",
         false, false, false, false, false},
        {"audit-verify", "sovereign-cli audit-verify", Status::Implemented,
         "host.audit", "Verifies local audit-chain integrity without mutating protected records.",
         false, false, false, false, false},
        {"approve", "sovereign-cli approve", Status::OwnerGated,
         "governance.owner_session", "Resolves a Governance decision using the authenticated active owner session.",
         true, false, false, false, true},
        {"chat-tools", "sovereign-cli chat-tools", Status::Implemented,
         "model.local", "Runs model-mediated tool planning; every invoked tool retains its own policy gate.",
         false, false, false, true, false},
        {"voice-route", "sovereign-cli voice-route", Status::OwnerGated,
         "host.voice", "Routes speech through the local voice subsystem after capability checks.",
         false, false, false, true, true},
        {"core-backup", "sovereign-cli core-backup", Status::OwnerGated,
         "host.backup", "Creates an owner-controlled encrypted Core archive; requires the owner recovery passphrase, not a CLI owner session.",
         false, false, false, false, true, true},
        {"plan-route", "sovereign-cli plan-route", Status::PlanOnly,
         "workspace_scope", "Produces a route/assignment plan; does not dispatch work.",
         false, false, false, false, false},
        {"policy-check", "sovereign-cli policy-check", Status::Implemented,
         "host.policy", "Read-only policy evaluation and explanation.",
         false, false, false, false, false},
        {"peer-export", "sovereign-cli peer-export", Status::OwnerGated,
         "peer_sync", "Exports an explicitly scoped peer bundle after owner decision verification.",
         true, true, false, false, true},
        {"doctor", "sovereign-cli doctor", Status::Implemented,
         "host.sys", "Read-only diagnostics; automatic repair is separately gated.",
         false, false, false, false, false},
        {"fleet-discover", "sovereign-cli fleet-discover", Status::Implemented,
         "local_registry", "Discovers the local host only; remote TCP probes fail closed until network scope is owner-approved.",
         false, false, false, false, false},
        {"agent-tick", "sovereign-cli agent-tick", Status::Implemented,
         "host.agent", "Runs a bounded local scheduler tick; each job retains its own policy checks.",
         false, false, false, false, false},
        {"node-heartbeat", "authenticated runtime-provider health receipt", Status::RuntimeUnavailable,
         "runtime.attestation", "Node health remains Unknown until a provider-issued authenticated receipt is verified.",
         false, false, true, false, false},
        {"node-terminal", "sovereign-cli node-terminal", Status::RuntimeUnavailable,
         "host.execute", "Workspace terminal fails closed; no host-shell fallback is permitted.",
         true, true, true, false, true},
        {"peer-sync", "core/sync::SyncService", Status::ServiceOnly,
         "peer_sync", "Synchronization service exists; no workspace-facing CLI tool contract is exposed yet.",
         true, true, false, false, true},
        {"desktop-drive", "sovereign-cli desktop-drive", Status::OwnerGated,
         "host.sys", "Desktop automation remains capability-gated and dry-run by default; consequential operations need separate approval.",
         false, false, false, false, true},
        {"deny", "sovereign-cli deny (alias to reject)", Status::Alias,
         "governance.owner_session", "Canonical deny alias resolves a Governance decision through the owner session.",
         true, false, false, false, true},
        {"node-provision", "sovereign-cli node-provision", Status::OwnerGated,
         "host.provision", "Owner-approved remote node bootstrap; not a workspace runtime provider.",
         true, true, false, false, true},
        {"node-apply-profile", "sovereign-cli node-apply-profile", Status::OwnerGated,
         "host.provision", "Owner-approved metadata/profile binding; does not create a runtime instance.",
         true, true, false, false, false},
    };
    return contracts;
}

const WorkspaceFunctionContract* FindWorkspaceFunctionContract(const std::string& id)
{
    for (const auto& contract : WorkspaceFunctionContracts())
    {
        if (contract.id == id)
            return &contract;
    }
    return nullptr;
}

const char* WorkspaceFunctionStatusName(WorkspaceFunctionStatus status) noexcept
{
    switch (status)
    {
        case WorkspaceFunctionStatus::Implemented: return "implemented";
        case WorkspaceFunctionStatus::PlanOnly: return "plan_only";
        case WorkspaceFunctionStatus::OwnerGated: return "owner_gated";
        case WorkspaceFunctionStatus::RuntimeUnavailable: return "runtime_unavailable";
        case WorkspaceFunctionStatus::ServiceOnly: return "service_only";
        case WorkspaceFunctionStatus::Alias: return "alias";
        case WorkspaceFunctionStatus::Unqualified: return "unqualified";
    }
    return "unknown";
}

} // namespace sovereign::workspace
