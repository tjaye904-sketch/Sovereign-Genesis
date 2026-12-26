#include "service_manager_provider.hpp"
#include "test_require.hpp"

#include <memory>
#include <string>
#include <vector>

namespace {

class FakeProcessProvider final : public sovereign::platform::ProcessProvider {
public:
    sovereign::platform::ProcessResult Run(
        const std::vector<std::string>& argv,
        const sovereign::platform::ProcessOptions& options) const override {
        ++calls;
        last_argv = argv;
        last_options = options;
        return next_result;
    }

    mutable int calls{0};
    mutable std::vector<std::string> last_argv;
    mutable sovereign::platform::ProcessOptions last_options;
    sovereign::platform::ProcessResult next_result;
};

} // namespace

int main() {
    using namespace sovereign::platform;

    const auto unsupported = CreateUnsupportedServiceManagerProvider();
    const auto unsupported_status = unsupported->Inspect("sovereign-daemon.service");
    REQUIRE(!unsupported_status.supported);
    REQUIRE(unsupported_status.error == "service_manager_provider_unavailable");
    const auto unsupported_action = unsupported->Apply(
        ServiceManagerAction::Start, "sovereign-daemon.service");
    REQUIRE(!unsupported_action.supported);
    REQUIRE(!unsupported_action.completed);

#ifdef __linux__
    auto process = std::make_shared<FakeProcessProvider>();
    SystemdServiceManagerConfig config;
    config.search_path = "/bin:/usr/bin";
    config.timeout = std::chrono::seconds(8);
    config.max_output_bytes = 4096;
    const auto provider = CreateNativeServiceManagerProvider(process, config);
    REQUIRE(provider != nullptr);

    process->next_result.started = true;
    process->next_result.exit_code = 0;
    process->next_result.stdout_data =
        "LoadState=loaded\n"
        "ActiveState=active\n"
        "SubState=running\n"
        "UnitFileState=enabled\n"
        "MainPID=1234\n"
        "Result=success\n";
    const auto status = provider->Inspect("sovereign-daemon.service");
    REQUIRE(status.supported);
    REQUIRE(status.found);
    REQUIRE(status.active);
    REQUIRE(status.load_state == "loaded");
    REQUIRE(status.active_state == "active");
    REQUIRE(status.sub_state == "running");
    REQUIRE(status.unit_file_state == "enabled");
    REQUIRE(status.main_pid == 1234);
    REQUIRE(status.result == "success");
    REQUIRE(status.error.empty());
    REQUIRE(process->last_argv == std::vector<std::string>({
        "systemctl", "--system", "--no-pager", "show",
        "--property=LoadState", "--property=ActiveState", "--property=SubState",
        "--property=UnitFileState", "--property=MainPID", "--property=Result",
        "sovereign-daemon.service"}));
    REQUIRE(process->last_options.capture_stdout);
    REQUIRE(process->last_options.timeout == std::chrono::seconds(8));
    REQUIRE(process->last_options.max_stdout_bytes == 4096);
    REQUIRE(process->last_options.environment_policy == ProcessEnvironmentPolicy::ExplicitOnly);
    REQUIRE(process->last_options.environment.size() == 3);
    REQUIRE(process->last_options.environment[0].first == "PATH");
    REQUIRE(process->last_options.environment[0].second == "/bin:/usr/bin");
    REQUIRE(process->last_options.environment[1].first == "LANG");
    REQUIRE(process->last_options.environment[1].second == "C");
    REQUIRE(process->last_options.environment[2].first == "LC_ALL");
    REQUIRE(process->last_options.environment[2].second == "C");

    process->next_result.stdout_data =
        "LoadState=not-found\nActiveState=inactive\nSubState=dead\n";
    const auto missing = provider->Inspect("missing.service");
    REQUIRE(!missing.found);
    REQUIRE(!missing.active);
    REQUIRE(missing.error == "systemd_unit_not_found");

    const int calls_before_invalid = process->calls;
    const auto invalid_unit = provider->Inspect("sovereign-daemon.service;touch /tmp/x");
    REQUIRE(invalid_unit.error == "service_manager_invalid_unit_name");
    REQUIRE(process->calls == calls_before_invalid);

    const std::vector<std::pair<ServiceManagerAction, std::string>> actions{
        {ServiceManagerAction::Start, "start"},
        {ServiceManagerAction::Stop, "stop"},
        {ServiceManagerAction::Restart, "restart"},
        {ServiceManagerAction::Enable, "enable"},
        {ServiceManagerAction::Disable, "disable"}
    };
    for (const auto& [action, command] : actions) {
        process->next_result = {};
        process->next_result.started = true;
        process->next_result.exit_code = 0;
        const auto applied = provider->Apply(action, "sovereign-daemon.service");
        REQUIRE(applied.supported);
        REQUIRE(applied.completed);
        REQUIRE(!applied.outcome_unknown);
        REQUIRE(applied.exit_code == 0);
        REQUIRE(applied.error.empty());
        REQUIRE(process->last_argv == std::vector<std::string>({
            "systemctl", "--system", command, "sovereign-daemon.service"}));
        REQUIRE(process->last_argv[0] != "sudo");
        REQUIRE(process->last_options.environment_policy ==
            ProcessEnvironmentPolicy::ExplicitOnly);
    }

    const auto invalid_action = provider->Apply(
        static_cast<ServiceManagerAction>(255), "sovereign-daemon.service");
    REQUIRE(invalid_action.error == "service_manager_unsupported_action");

    const int calls_before_invalid_apply = process->calls;
    const auto invalid_apply = provider->Apply(
        ServiceManagerAction::Restart, "-bad.service");
    REQUIRE(invalid_apply.error == "service_manager_invalid_unit_name");
    REQUIRE(process->calls == calls_before_invalid_apply);

    process->next_result = {};
    process->next_result.error = "process_provider_unavailable";
    const auto unavailable = provider->Apply(
        ServiceManagerAction::Start, "sovereign-daemon.service");
    REQUIRE(!unavailable.completed);
    REQUIRE(unavailable.error == "systemctl_process_start_failed");

    process->next_result = {};
    process->next_result.started = true;
    process->next_result.timed_out = true;
    const auto timed_out = provider->Apply(
        ServiceManagerAction::Restart, "sovereign-daemon.service");
    REQUIRE(timed_out.error == "systemctl_command_timed_out");

    process->next_result = {};
    process->next_result.started = true;
    process->next_result.exit_code = 1;
    const auto failed = provider->Apply(
        ServiceManagerAction::Stop, "sovereign-daemon.service");
    REQUIRE(failed.exit_code == 1);
    REQUIRE(failed.outcome_unknown);
    REQUIRE(failed.error == "systemctl_action_failed_exit_code_1");

    process->next_result = {};
    process->next_result.started = true;
    process->next_result.exit_code = 0;
    process->next_result.stdout_data =
        "LoadState=loaded\nActiveState=inactive\nMainPID=not-a-pid\n";
    const auto malformed_pid = provider->Inspect("sovereign-daemon.service");
    REQUIRE(malformed_pid.error == "systemd_status_invalid_main_pid");

    SystemdServiceManagerConfig invalid_config;
    invalid_config.executable.clear();
    const auto invalid_provider = CreateNativeServiceManagerProvider(process, invalid_config);
    REQUIRE(invalid_provider->Inspect("sovereign-daemon.service").error ==
        "systemd_provider_invalid_config");
#else
    const auto native = CreateNativeServiceManagerProvider();
    const auto native_status = native->Inspect("sovereign-daemon.service");
    REQUIRE(!native_status.supported);
    REQUIRE(native_status.error == "service_manager_provider_unavailable");
#endif

    return 0;
}
