#include "action_executor.hpp"
#include "cognitive_service.hpp"
#include "governance_service.hpp"
#include "test_require.hpp"
#include <filesystem>
#include <iostream>
#include <memory>

int main()
{
    using namespace sovereign::executor;
    namespace gov = sovereign::governance;
    namespace cog = sovereign::cognitive;

    const auto dir = std::filesystem::temp_directory_path() / "sov_exec_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    gov::GovernanceService governance;
    REQUIRE(governance.Open(dir) == gov::GovernanceError::Ok);
    cog::CognitiveService cognitive(governance, nullptr);
    auto metrics = std::make_shared<sovereign::observability::MetricStore>();
    ActionExecutor executor(cognitive, nullptr, metrics, "executor-test");

    int calls = 0;
    executor.RegisterHandler("deploy", [&](const std::string&) {
        Result<std::string> r;
        r.value = "deployed";
        ++calls;
        return r;
    });

    sovereign::PrincipalId user{};
    user.bytes[0] = 3;
    auto rec = cognitive.RecommendAction(user, "deploy", "ship", "ev");
    REQUIRE(rec.Ok());

    auto denied = executor.Execute("deploy", rec.value.governance_decision_id);
    REQUIRE(denied.error == ExecutorError::NotApproved);
    REQUIRE(calls == 0);

    gov::PrincipalId owner{};
    owner.bytes[0] = 1;
    gov::DecisionId did{};
    did.bytes = rec.value.governance_decision_id;
    REQUIRE(governance.Approve(owner, true, did, "yes").Ok());

    auto ok = executor.Execute("deploy", rec.value.governance_decision_id);
    REQUIRE(ok.Ok());
    REQUIRE(ok.value.succeeded);
    REQUIRE(calls == 1);

    const auto execution_metrics = metrics->Snapshot();
    REQUIRE(execution_metrics.size() == 6);
    std::size_t attempts = 0;
    std::size_t denials = 0;
    std::size_t successes = 0;
    std::size_t durations = 0;
    for (const auto& metric : execution_metrics)
    {
        REQUIRE(metric.source_id == "action_executor");
        REQUIRE(metric.scope_type == sovereign::observability::MetricScopeType::System);
        REQUIRE(metric.scope_id == "executor-test");
        REQUIRE(metric.retention == sovereign::observability::MetricRetentionClass::Transient);
        REQUIRE(metric.workspace_id.empty());
        REQUIRE(metric.session_id.empty());
        REQUIRE(metric.provenance_ref == "action_executor.execute");
        REQUIRE(metric.metric_id.find("deploy") == std::string::npos);
        if (metric.metric_id == "execution.attempts")
            ++attempts;
        else if (metric.metric_id == "execution.denied")
            ++denials;
        else if (metric.metric_id == "execution.successes")
            ++successes;
        else if (metric.metric_id == "execution.duration_ms")
            ++durations;
    }
    REQUIRE(attempts == 2);
    REQUIRE(denials == 1);
    REQUIRE(successes == 1);
    REQUIRE(durations == 2);

    governance.Close();
    std::filesystem::remove_all(dir, ec);
    std::cout << "action_executor_smoke_test: OK\n";
    return 0;
}
