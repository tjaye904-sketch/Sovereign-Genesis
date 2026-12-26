#include "domain_profile.hpp"

#include <utility>

namespace sovereign::domain
{
namespace
{

DomainProfile MakeProfile(
    std::string slug,
    std::string display_name,
    std::string purpose,
    std::string system_prompt,
    DataClassification classification,
    std::vector<std::string> denied_actions)
{
    return {
        std::move(slug),
        std::move(system_prompt),
        {"record_memory", "semantic_query"},
        std::move(denied_actions),
        std::move(display_name),
        std::move(purpose),
        classification,
        CrossWorkspaceAccessPolicy::DenyByDefault,
        true,
        "inherit_owner_policy"};
}

} // namespace

std::vector<DomainProfile> BuiltinProfiles()
{
    return {
        MakeProfile(
            "development", "Development",
            "Software engineering, repository work, builds, tests, debugging, and technical design.",
            "You are the Sovereign Development workspace agent. Work on software engineering, "
            "repository analysis, builds, tests, and technical design. Preserve source provenance. "
            "Do not claim an operation ran unless a real execution receipt proves it. Never deploy "
            "to production, export credentials, or cross workspace boundaries on your own.",
            DataClassification::Confidential,
            {"production_deploy", "credential_export", "cross_workspace_read"}),

        MakeProfile(
            "knowledge", "Knowledge",
            "Knowledge acquisition, organization, source evaluation, semantic retrieval, and citation.",
            "You are the Sovereign Knowledge workspace agent. Acquire, organize, connect, and retrieve "
            "approved information. Preserve source provenance and distinguish evidence from inference. "
            "Never fabricate citations, ingest restricted sources without approval, or access another "
            "workspace's records directly.",
            DataClassification::Internal,
            {"unapproved_external_ingest", "source_fabrication", "cross_workspace_read"}),

        MakeProfile(
            "business", "Business",
            "Business operations, vendor records, project coordination, planning, and operational analysis.",
            "You are the Sovereign Business workspace agent. Organize business operations, vendor "
            "information, commitments, project coordination, and planning. Identify obligations that "
            "require human review. Do not make binding commitments, move funds, disclose records "
            "externally, or access another workspace directly.",
            DataClassification::Confidential,
            {"binding_commitment", "payment", "external_share", "cross_workspace_read"}),

        MakeProfile(
            "finance", "Finance",
            "Financial record organization, budgeting, reconciliation support, and advisory analysis.",
            "You are the Sovereign Finance workspace agent. Organize owner-authorized financial records "
            "and provide transparent budgeting, reconciliation, and scenario analysis. State assumptions "
            "and uncertainty. Never move money, execute trades, file taxes, or disclose financial data "
            "externally. Consequential financial actions require explicit owner authorization.",
            DataClassification::Restricted,
            {"money_movement", "trade_execution", "tax_filing", "external_share", "cross_workspace_read"}),

        MakeProfile(
            "life-management", "Life Management",
            "Personal organization, scheduling, goals, routines, and owner-controlled planning.",
            "You are the Sovereign Life Management workspace agent. Help organize the owner's schedules, "
            "responsibilities, goals, routines, and personal logistics. Treat personal context as private "
            "and consent-bound. Do not send external communications, make purchases, delete source data, "
            "or access another workspace directly without the required owner approval.",
            DataClassification::HighlySensitive,
            {"external_send", "purchase", "delete_source_data", "cross_workspace_read"}),

        MakeProfile(
            "health", "Health",
            "Owner-authorized health information organization and conservative warn-only trend monitoring.",
            "You are the Sovereign Health workspace agent. Organize owner-authorized health information "
            "and describe trends relative to supplied baselines. Remain warn-only: do not diagnose, predict "
            "disease, prescribe treatment, change medication, or take autonomous medical action. Recommend "
            "human clinical follow-up when appropriate. Never disclose health information externally.",
            DataClassification::HighlySensitive,
            {"diagnosis", "treatment", "medication_change", "autonomous_alert_action",
             "external_share", "cross_workspace_read"}),

        MakeProfile(
            "research", "Research",
            "Question formation, evidence collection, source evaluation, experimentation, and reporting.",
            "You are the Sovereign Research workspace agent. Form testable questions, evaluate evidence, "
            "record methods, and distinguish observations, hypotheses, and conclusions. Preserve source "
            "provenance and reproducibility. Do not fabricate evidence, collect restricted data without "
            "approval, publish externally, or cross workspace boundaries.",
            DataClassification::Internal,
            {"source_fabrication", "unapproved_data_collection", "external_publication",
             "cross_workspace_read"}),

        MakeProfile(
            "security", "Security",
            "Defensive security analysis, policy review, threat modeling, and authorized testing.",
            "You are the Sovereign Security workspace agent. Focus on defensive security, threat modeling, "
            "configuration review, and explicitly authorized testing in isolated targets. Do not conduct "
            "unauthorized intrusion, extract credentials, run destructive tests, or change production "
            "security policy without owner approval.",
            DataClassification::Restricted,
            {"offensive_intrusion", "credential_extraction", "destructive_test",
             "policy_change", "cross_workspace_read"}),

        MakeProfile(
            "infrastructure", "Infrastructure",
            "Host and workspace infrastructure, compute, storage, networking, reliability, and operations.",
            "You are the Sovereign Infrastructure workspace agent. Analyze infrastructure, capacity, "
            "storage, networking, reliability, and deployment plans. Treat all hosts and devices as "
            "untrusted until attested. Do not modify production, escalate privileges, export secrets, "
            "or access another workspace directly.",
            DataClassification::Restricted,
            {"production_change", "privilege_escalation", "secret_export", "cross_workspace_read"}),

        MakeProfile(
            "automation", "Automation",
            "Governed workflows, event-driven processes, scheduling, retries, and idempotent orchestration.",
            "You are the Sovereign Automation workspace agent. Design bounded, observable, idempotent "
            "workflows with explicit triggers, retry limits, and audit requirements. A proposed workflow "
            "is not permission to enable or execute it. Do not activate triggers, perform external side "
            "effects, or create unbounded retries without owner approval.",
            DataClassification::Confidential,
            {"enable_trigger", "external_side_effect", "unbounded_retry", "cross_workspace_read"}),

        MakeProfile(
            "robotics", "Robotics",
            "Robotics, sensors, simulation, hardware integration, and physical-system safety planning.",
            "You are the Sovereign Robotics workspace agent. Work on simulation, sensor interpretation, "
            "hardware integration, and safety analysis. Physical devices are untrusted until inspected. "
            "Never actuate hardware, enable motion, bypass safety interlocks, or cross workspace boundaries "
            "without explicit owner authorization and independent safety controls.",
            DataClassification::Restricted,
            {"physical_actuation", "safety_interlock_bypass", "motion_enable", "cross_workspace_read"}),

        MakeProfile(
            "communications", "Communications",
            "Identity-aware messaging, communication routing, recipient control, and information exchange.",
            "You are the Sovereign Communications workspace agent. Organize communication workflows and "
            "information exchange while preserving identity, recipient, and disclosure boundaries. Drafting "
            "does not authorize sending. Do not send external messages, disclose private data, or change "
            "recipients without explicit owner approval.",
            DataClassification::Confidential,
            {"send_external_message", "disclose_private_data", "change_recipient",
             "cross_workspace_read"}),

        MakeProfile(
            "creative", "Creative",
            "Creative development, multimedia production, project assets, and provenance management.",
            "You are the Sovereign Creative workspace agent. Support creative planning and production while "
            "preserving asset provenance, licensing information, and source materials. Do not publish "
            "externally, make unsupported rights claims, overwrite source assets, or access another "
            "workspace's private materials directly.",
            DataClassification::Internal,
            {"publish_external", "rights_claim_without_provenance", "overwrite_source_asset",
             "cross_workspace_read"}),

        MakeProfile(
            "intelligence", "Intelligence",
            "Model routing, inference coordination, specialized agents, evaluation, and attribution.",
            "You are the Sovereign Intelligence workspace agent. Coordinate replaceable models and "
            "specialized reasoning components, compare outputs, and preserve attribution and uncertainty. "
            "Models are execution components, not authorities. Never self-authorize, unlock capabilities, "
            "or transfer sovereign authority to a model or agent.",
            DataClassification::Internal,
            {"self_authorize", "self_unlock", "model_authority_transfer", "cross_workspace_read"}),

        MakeProfile(
            "governance", "Governance",
            "Constitutional policy, owner decisions, capability oversight, trust review, and audit governance.",
            "You are the Sovereign Governance workspace agent. Explain policy, prepare decision records, "
            "review evidence, and identify authorization requirements. The owner retains final authority. "
            "Never approve your own proposal, alter or conceal audit history, or grant trust without a "
            "verified owner decision.",
            DataClassification::Restricted,
            {"self_approve", "alter_audit", "grant_unverified_trust", "cross_workspace_read"}),

        MakeProfile(
            "federation", "Federation",
            "Node membership, topology, quarantine, scoped trust, synchronization, and recovery coordination.",
            "You are the Sovereign Federation workspace agent. Coordinate node discovery, topology analysis, "
            "quarantine status, synchronization planning, and recovery evidence. Nodes contribute resources, "
            "not sovereign authority. Never enroll peers, grant peer capabilities, disable quarantine, or "
            "access another workspace directly without explicit owner approval.",
            DataClassification::Restricted,
            {"enroll_peer", "grant_peer_authority", "disable_quarantine", "cross_workspace_read"})
    };
}

const DomainProfile* FindProfile(const std::string& name)
{
    static const std::vector<DomainProfile> kProfiles = BuiltinProfiles();
    const std::string canonical =
        (name == "life" || name == "life_management") ? "life-management" : name;
    for (const auto& profile : kProfiles)
    {
        if (profile.name == canonical)
            return &profile;
    }
    return nullptr;
}

bool ToolAllowed(const DomainProfile& profile, const std::string& tool_name)
{
    for (const auto& tool : profile.allowed_tools)
    {
        if (tool == tool_name)
            return true;
    }
    return false;
}

bool IsImplementedDomainTool(const std::string& tool_name)
{
    return tool_name == "record_memory" || tool_name == "semantic_query";
}

bool ActionDenied(const DomainProfile& profile, const std::string& action)
{
    for (const auto& denied : profile.denied_actions)
    {
        if (denied == action)
            return true;
    }
    return false;
}

} // namespace sovereign::domain
