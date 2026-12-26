#include "domain_tool_runner.hpp"
#include "domain_profile.hpp"
#include "workspace_blueprints.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <vector>

int main()
{
    const auto root = std::filesystem::temp_directory_path() / "sovereign-domain-tool-scope-smoke";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    assert(!ec);

    sovereign::memory::MemoryEngine memory;
    assert(memory.Open(root / "memory") == sovereign::memory::MemoryError::Ok);
    sovereign::semantic::SemanticStore semantic;
    assert(semantic.Open(root / "semantic") == sovereign::semantic::SemanticError::Ok);

    sovereign::observability::MetricStore metrics;
    sovereign::domain::DomainToolRunner runner(memory, semantic, &metrics, "domain-test");
    const auto profiles = sovereign::domain::BuiltinProfiles();
    assert(profiles.size() == 16);
    const std::vector<std::string> expected_profiles = {
        "development", "knowledge", "business", "finance", "life-management",
        "health", "research", "security", "infrastructure", "automation",
        "robotics", "communications", "creative", "intelligence", "governance",
        "federation"};
    const auto canonical_names_path = std::filesystem::path(__FILE__).parent_path() /
                                      "../../core/domain/workspace_names_16.txt";
    std::ifstream canonical_names_file(canonical_names_path);
    assert(canonical_names_file.is_open());
    std::vector<std::string> canonical_names;
    for (std::string slug; std::getline(canonical_names_file, slug);)
        canonical_names.push_back(slug);
    assert(canonical_names == expected_profiles);
    const auto& blueprints = sovereign::workspace::StagedBlueprints();
    assert(blueprints.size() == expected_profiles.size());
    for (std::size_t i = 0; i < expected_profiles.size(); ++i)
        assert(blueprints[i].slug == expected_profiles[i]);

    std::set<std::string> unique_slugs;
    for (std::size_t i = 0; i < expected_profiles.size(); ++i)
    {
        const auto& expected = expected_profiles[i];
        const auto* profile = sovereign::domain::FindProfile(expected);
        assert(profile != nullptr);
        assert(profile->name == expected);
        assert(profiles[i].name == expected);
        assert(unique_slugs.insert(profile->name).second);
        assert(sovereign::domain::ActionDenied(*profile, "cross_workspace_read"));
        assert(!profile->display_name.empty());
        assert(!profile->purpose.empty());
        assert(!profile->system_prompt.empty());
        assert(!profile->denied_actions.empty());
        assert(profile->cross_workspace_access ==
               sovereign::domain::CrossWorkspaceAccessPolicy::DenyByDefault);
        assert(profile->owner_approval_required_for_consequential_actions);
        assert(profile->retention_policy == "inherit_owner_policy");
        for (const auto& tool : profile->allowed_tools)
            assert(sovereign::domain::IsImplementedDomainTool(tool));
    }
    assert(sovereign::domain::IsImplementedDomainTool("record_memory"));
    assert(sovereign::domain::IsImplementedDomainTool("semantic_query"));
    assert(!sovereign::domain::IsImplementedDomainTool("code_search"));
    assert(!sovereign::domain::IsImplementedDomainTool("run_tests"));
    assert(!sovereign::domain::IsImplementedDomainTool("archive_store"));

    const auto* development = sovereign::domain::FindProfile("development");
    const auto* health = sovereign::domain::FindProfile("health");
    const auto* finance = sovereign::domain::FindProfile("finance");
    const auto* life_management = sovereign::domain::FindProfile("life-management");
    assert(development != nullptr && health != nullptr && finance != nullptr &&
           life_management != nullptr);
    assert(health->data_classification ==
           sovereign::domain::DataClassification::HighlySensitive);
    assert(life_management->data_classification ==
           sovereign::domain::DataClassification::HighlySensitive);
    assert(finance->data_classification ==
           sovereign::domain::DataClassification::Restricted);
    assert(sovereign::domain::ToolAllowed(*development, "record_memory"));
    assert(!sovereign::domain::ToolAllowed(*development, "code_search"));

    sovereign::domain::ToolCallRequest record_dev;
    record_dev.name = "record_memory";
    record_dev.arguments_json = "private development workspace marker";
    const auto dev_write = runner.Run(*development, record_dev);
    assert(dev_write.allowed && dev_write.ok);

    sovereign::domain::ToolCallRequest record_health;
    record_health.name = "record_memory";
    record_health.arguments_json = "private health workspace marker";
    const auto health_write = runner.Run(*health, record_health);
    assert(health_write.allowed && health_write.ok);

    const auto dev_memory = memory.Search("private", "development", 10);
    const auto health_memory = memory.Search("private", "health", 10);
    assert(dev_memory.Ok() && dev_memory.value.size() == 1);
    assert(health_memory.Ok() && health_memory.value.size() == 1);
    assert(dev_memory.value.front().metadata.workspace == "development");
    assert(health_memory.value.front().metadata.workspace == "health");

    sovereign::domain::ToolCallRequest query_dev;
    query_dev.name = "semantic_query";
    query_dev.arguments_json = "private development workspace marker";
    const auto dev_query = runner.Run(*development, query_dev);
    assert(dev_query.allowed && dev_query.ok);
    assert(dev_query.detail.find("private development workspace marker") != std::string::npos);
    assert(dev_query.detail.find("private health workspace marker") == std::string::npos);

    sovereign::domain::ToolCallRequest query_health;
    query_health.name = "semantic_query";
    query_health.arguments_json = "private development workspace marker";
    const auto health_query = runner.Run(*health, query_health);
    assert(health_query.allowed && health_query.ok);
    assert(health_query.detail.find("private development workspace marker") == std::string::npos);

    sovereign::domain::ToolCallRequest unsupported;
    unsupported.name = "code_search";
    unsupported.arguments_json = "main.cpp";
    const auto stub = runner.Run(*development, unsupported);
    assert(!stub.allowed && !stub.ok);
    assert(stub.detail == "tool not allowed in domain development");

    const auto tool_metrics = metrics.Snapshot();
    assert(tool_metrics.size() == 15);
    std::size_t tool_calls = 0;
    std::size_t tool_successes = 0;
    std::size_t tool_denials = 0;
    std::size_t tool_durations = 0;
    for (const auto& metric : tool_metrics)
    {
        assert(metric.source_id == "domain_tool_runner");
        assert(metric.scope_type == sovereign::observability::MetricScopeType::System);
        assert(metric.scope_id == "domain-test");
        assert(metric.retention == sovereign::observability::MetricRetentionClass::Transient);
        assert(metric.workspace_id.empty());
        assert(metric.session_id.empty());
        assert(metric.provenance_ref == "domain_tool.run");
        assert(metric.metric_id.find("private") == std::string::npos);
        if (metric.metric_id == "tool.calls")
            ++tool_calls;
        else if (metric.metric_id == "tool.successes")
            ++tool_successes;
        else if (metric.metric_id == "tool.denied")
            ++tool_denials;
        else if (metric.metric_id == "tool.duration_ms")
            ++tool_durations;
    }
    assert(tool_calls == 5);
    assert(tool_successes == 4);
    assert(tool_denials == 1);
    assert(tool_durations == 5);

    const auto* life = sovereign::domain::FindProfile("life");
    const auto* canonical_life = sovereign::domain::FindProfile("life-management");
    assert(life != nullptr && canonical_life != nullptr);
    assert(life->name == "life-management");
    assert(canonical_life->name == "life-management");

    std::filesystem::remove_all(root, ec);
    return 0;
}
