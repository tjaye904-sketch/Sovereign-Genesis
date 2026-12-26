#include "sovereign_host.hpp"
#include "test_require.hpp"

#include <filesystem>
#include <iostream>

int main()
{
    const auto root = std::filesystem::temp_directory_path() /
        "sov_purpose_runtime_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    sovereign::product::HostConfig cfg;
    cfg.data_root = root;
    sovereign::product::SovereignHost host(cfg);

    REQUIRE(host.Open());

    const auto& packs = host.Purpose().BuiltinPacks();
    REQUIRE(!packs.empty());

    const auto research = host.Purpose().Find("research.web_collect");
    REQUIRE(research.has_value());
    REQUIRE(research->allowed_hosts.size() >= 1);
    REQUIRE(research->allowed_apps.empty());
    REQUIRE(research->allowed_tools.size() == 2);
    REQUIRE(research->steps.size() == 2);

    const auto research_hosts_before_seed = research->allowed_hosts;
    const auto research_tools_before_seed = research->allowed_tools;
    const auto research_steps_before_seed = research->steps.size();
    static_cast<void>(host.Purpose().SeedDefaultLibrary({}));
    const auto research_after_seed = host.Purpose().Find("research.web_collect");
    REQUIRE(research_after_seed.has_value());
    REQUIRE(research_after_seed->allowed_hosts == research_hosts_before_seed);
    REQUIRE(research_after_seed->allowed_tools == research_tools_before_seed);
    REQUIRE(research_after_seed->steps.size() == research_steps_before_seed);

    sovereign::product::PurposeRuntime builtin_runtime;
    const auto builtin_research = builtin_runtime.Find("research.web_collect");
    REQUIRE(builtin_research.has_value());
    REQUIRE(builtin_research->steps.size() == 2);
    const auto builtin_run = builtin_runtime.Run(
        "research.web_collect", "https://docs.python.org/3/", "built-in research plan");
    REQUIRE(builtin_run.allowed);
    REQUIRE(!builtin_run.executed);

    auto allow = host.Purpose().CanRun(
        *research,
        "browser_open",
        "https://docs.python.org/3/",
        "open docs for reference");
    REQUIRE(allow.allowed);
    REQUIRE(allow.reason.empty());

    auto canonical = host.Purpose().CanRun(
        *research,
        "browser.open",
        "https://docs.python.org/3/",
        "open docs via canonical host automation name");
    REQUIRE(canonical.allowed);
    REQUIRE(canonical.reason.empty());

    auto http_url = host.Purpose().CanRun(
        *research,
        "browser_open",
        "http://docs.python.org/3/",
        "plain HTTP must be rejected");
    REQUIRE(!http_url.allowed);

    auto javascript_url = host.Purpose().CanRun(
        *research,
        "browser_open",
        "javascript://docs.python.org/3/",
        "non-HTTPS schemes must be rejected");
    REQUIRE(!javascript_url.allowed);

    auto file_url = host.Purpose().CanRun(
        *research,
        "browser_open",
        "file:///etc/passwd",
        "local file URLs must be rejected");
    REQUIRE(!file_url.allowed);

    auto empty_target = host.Purpose().CanRun(
        *research,
        "browser_open",
        {},
        "an explicit URL is required");
    REQUIRE(!empty_target.allowed);

    const std::string control_injection_url =
        "https://docs.python.org/3/\r\nHost: evil.example";
    auto control_injection = host.Purpose().CanRun(
        *research,
        "browser_open",
        control_injection_url,
        "control characters in a URL must be rejected");
    REQUIRE(!control_injection.allowed);

    auto invalid_port = host.Purpose().CanRun(
        *research,
        "browser_open",
        "https://docs.python.org:444/3/",
        "nonstandard ports must be rejected");
    REQUIRE(!invalid_port.allowed);

    auto standard_port = host.Purpose().CanRun(
        *research,
        "browser_open",
        "https://docs.python.org:443/3/",
        "the standard HTTPS port is allowed");
    REQUIRE(standard_port.allowed);

    auto suffix_host = host.Purpose().CanRun(
        *research,
        "browser_open",
        "https://docs.python.org.evil.example/",
        "host suffix confusion must be rejected");
    REQUIRE(!suffix_host.allowed);

    auto credential_host = host.Purpose().CanRun(
        *research,
        "browser_open",
        "https://docs.python.org@evil.example/",
        "URL userinfo must be rejected");
    REQUIRE(!credential_host.allowed);

    auto app_launch = host.Purpose().CanRun(
        *research,
        "app.launch",
        "https://docs.python.org/3/",
        "research purpose must not launch applications");
    REQUIRE(!app_launch.allowed);

    auto screenshot = host.Purpose().CanRun(
        *research,
        "browser_screenshot",
        "https://docs.python.org/3/",
        "research purpose is text-only");
    REQUIRE(!screenshot.allowed);

    auto desktop_capture = host.Purpose().CanRun(
        *research,
        "desktop_snapshot",
        "https://docs.python.org/3/",
        "research purpose must not capture the desktop");
    REQUIRE(!desktop_capture.allowed);

    auto notify = host.Purpose().CanRun(
        *research,
        "os.notify",
        "https://docs.python.org/3/",
        "research purpose must not trigger notifications");
    REQUIRE(!notify.allowed);

    auto deny = host.Purpose().CanRun(
        *research,
        "browser_open",
        "https://example.com",
        "unexpected host");
    REQUIRE(!deny.allowed);
    REQUIRE(!deny.reason.empty());

    auto critical = host.Purpose().CanRun(
        *research,
        "download_file",
        "https://docs.python.org/3/",
        "download arbitrary artifact");
    REQUIRE(!critical.allowed);
    REQUIRE(!critical.reason.empty());

    host.Purpose().StartPurpose(research->id, "operator verification");
    host.Purpose().LogAction(research->id, "browser_open", "https://docs.python.org/3/", "open docs page");
    REQUIRE(host.Purpose().CurrentPurposeId() == research->id);
    auto history = host.Purpose().ActionLog();
    REQUIRE(!history.empty());
    REQUIRE(history.back().purpose_id == research->id);

    const auto session_path = root / "purpose-session-state.json";
    REQUIRE(host.Purpose().SaveSession(session_path));

    sovereign::product::PurposeRuntime reloaded;
    REQUIRE(reloaded.LoadSession(session_path));
    REQUIRE(reloaded.CurrentPurposeId() == research->id);
    REQUIRE(!reloaded.ActionLog().empty());
    REQUIRE(reloaded.ActionLog().back().purpose_id == research->id);

    // --- L8: Governed purpose runner (CapabilityGate + GovernanceService + AuditLog) ---
    const auto audit_before = host.Audit().ListByCategory("governance", 200);
    REQUIRE(audit_before.Ok());
    const std::size_t initial_gov_audits = audit_before.value.size();

    // 1. Baseline Run() validates a plan; it does not execute its steps.
    auto run_ok = host.Purpose().Run("research.web_collect", "https://docs.python.org/3/", "l8 allow check");
    if (!run_ok.allowed)
    {
        std::cerr << "purpose run denied: " << run_ok.reason << "\\n";
        for (const auto& step : run_ok.steps)
        {
            std::cerr << "step=" << step.action << " target=" << step.target
                      << " allowed=" << step.allowed << " reason=" << step.reason << "\\n";
        }
    }
    REQUIRE(run_ok.allowed);
    REQUIRE(!run_ok.executed);
    REQUIRE(run_ok.reason == "purpose_plan_validated_not_executed");
    REQUIRE(run_ok.steps.size() == 2);
    REQUIRE(run_ok.steps[0].action == "browser_open");
    REQUIRE(run_ok.steps[1].action == "browser_snapshot");
    for (const auto& step : run_ok.steps)
    {
        REQUIRE(step.allowed);
    }

    auto run_missing_target = host.Purpose().Run(
        "research.web_collect", {}, "missing URL must fail closed");
    REQUIRE(!run_missing_target.allowed);
    REQUIRE(!run_missing_target.executed);

    sovereign::product::PurposePack empty_plan;
    empty_plan.id = "research.empty_plan";
    empty_plan.purpose_id = "research.empty_plan";
    empty_plan.allowed_tools = {"browser_open"};
    REQUIRE(host.Purpose().RegisterPack(empty_plan));
    auto run_empty_plan = host.Purpose().Run(
        "research.empty_plan", "https://docs.python.org/3/", "empty plan must fail closed");
    REQUIRE(!run_empty_plan.allowed);
    REQUIRE(!run_empty_plan.executed);

    // 2. CapabilityGate blocks Run() when host.purpose is disabled
    REQUIRE(host.Capabilities().SetEnabled("host.purpose", false).Ok());
    auto run_cap_denied = host.Purpose().Run("research.web_collect", "https://docs.python.org/3/", "l8 cap deny");
    REQUIRE(!run_cap_denied.allowed);
    REQUIRE(!run_cap_denied.executed);
    REQUIRE(!run_cap_denied.reason.empty());
    REQUIRE(host.Capabilities().SetEnabled("host.purpose", true).Ok());

    // 3. High-risk pack requires GovernanceService approval
    sovereign::product::PurposePack high_pack;
    high_pack.id = "ops.high_risk_probe";
    high_pack.purpose_id = "ops.high_risk_probe";
    high_pack.description = "High risk purpose pack for L8 governance gate test";
    high_pack.risk = sovereign::product::PurposeRisk::High;
    high_pack.allowed_tools = {"browser_open"};
    high_pack.allowed_hosts = {"docs.python.org"};
    high_pack.steps.push_back(sovereign::product::PurposeStep{
        .action = "browser_open",
        .target = "https://docs.python.org/3/",
        .detail = "open docs under high risk"});
    REQUIRE(host.Purpose().RegisterPack(high_pack));

    auto high_denied = host.Purpose().Run("ops.high_risk_probe", "https://docs.python.org/3/", "high risk unapproved");
    REQUIRE(!high_denied.allowed);
    REQUIRE(!high_denied.executed);
    REQUIRE(high_denied.reason == "governance_approval_required");

    // Configure governance auto-approval rule for ops.high_risk_probe and retry
    sovereign::governance::GovernanceRule allow_rule;
    allow_rule.action = "purpose.run.ops.high_risk_probe";
    allow_rule.allow_auto_approval = true;
    allow_rule.minimum_auto_approve_role = sovereign::governance::GovernanceRole::Operator;
    allow_rule.minimum_approval_authority_role = sovereign::governance::GovernanceRole::Owner;
    host.Governance().SetRule(allow_rule);

    auto high_allowed = host.Purpose().Run("ops.high_risk_probe", "https://docs.python.org/3/", "high risk approved");
    REQUIRE(high_allowed.allowed);
    REQUIRE(!high_allowed.executed);
    REQUIRE(high_allowed.reason == "purpose_plan_validated_not_executed");

    // 4. AuditLog captured allow and deny events
    const auto audit_after = host.Audit().ListByCategory("governance", 200);
    REQUIRE(audit_after.Ok());
    REQUIRE(audit_after.value.size() > initial_gov_audits);

    host.Close();
    std::filesystem::remove_all(root, ec);
    std::cout << "sovereign_purpose_runtime_smoke_test: OK\n";
    return 0;
}
