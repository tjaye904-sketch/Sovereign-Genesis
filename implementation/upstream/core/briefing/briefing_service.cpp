#include "briefing_service.hpp"

#include <sstream>

namespace sovereign::briefing
{

BriefingService::BriefingService(
    goals::GoalsService& goals,
    governance::GovernanceService& governance,
    memory::MemoryEngine& memory,
    workspace::WorkspaceService& workspace,
    audit::AuditLog& audit)
    : goals_(goals)
    , governance_(governance)
    , memory_(memory)
    , workspace_(workspace)
    , audit_(audit)
{
}

SystemBrief BriefingService::Build() const
{
    SystemBrief brief;

    BriefSection goals_sec;
    goals_sec.title = "Active goals";
    auto goals = goals_.ListActive();
    if (goals.Ok())
    {
        // Sort-ish by priority desc via simple insertion
        auto list = goals.value;
        for (std::size_t i = 0; i < list.size(); ++i)
        {
            for (std::size_t j = i + 1; j < list.size(); ++j)
            {
                if (list[j].priority > list[i].priority)
                    std::swap(list[i], list[j]);
            }
        }
        for (const auto& g : list)
        {
            goals_sec.lines.push_back(
                "[" + std::to_string(g.priority) + "] " + g.title +
                (g.workspace_name.empty() ? "" : (" @" + g.workspace_name)));
        }
    }
    if (goals_sec.lines.empty())
        goals_sec.lines.push_back("(none)");
    brief.sections.push_back(goals_sec);

    BriefSection gov;
    gov.title = "Pending governance decisions";
    auto pending = governance_.ListPending();
    if (pending.Ok())
    {
        for (const auto& d : pending.value)
            gov.lines.push_back(d.action + " — " + d.summary);
    }
    if (gov.lines.empty())
        gov.lines.push_back("(none)");
    brief.sections.push_back(gov);

    BriefSection ws;
    ws.title = "Workspaces";
    auto wlist = workspace_.List();
    if (wlist.Ok())
    {
        for (const auto& w : wlist.value)
        {
            if (w.status == workspace::WorkspaceStatus::Active)
                ws.lines.push_back(w.name + " (" + w.kind + ")");
        }
    }
    if (ws.lines.empty())
        ws.lines.push_back("(none)");
    brief.sections.push_back(ws);

    // A system-wide brief has no single workspace authority. Do not inject
    // host-global memory into it; scoped briefing requires an explicit
    // workspace-aware API and owner-approved cross-workspace scope.

    BriefSection aud;
    aud.title = "Recent audit";
    auto al = audit_.List(5);
    if (al.Ok())
    {
        for (const auto& e : al.value)
            aud.lines.push_back(e.category + "/" + e.action + " " + e.detail);
    }
    if (aud.lines.empty())
        aud.lines.push_back("(none)");
    brief.sections.push_back(aud);

    std::ostringstream oss;
    oss << "=== Sovereign system brief ===\n";
    for (const auto& sec : brief.sections)
    {
        oss << "\n## " << sec.title << "\n";
        for (const auto& line : sec.lines)
            oss << "  - " << line << "\n";
    }
    brief.rendered_text = oss.str();
    return brief;
}

} // namespace sovereign::briefing
