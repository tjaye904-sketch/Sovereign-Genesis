#include "process_provider.hpp"
#include "test_require.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifdef __linux__
#include <unistd.h>
#endif

namespace {

class RecordingProcessProvider final : public sovereign::platform::ProcessProvider {
public:
    sovereign::platform::ProcessResult Run(
        const std::vector<std::string>& argv,
        const sovereign::platform::ProcessOptions& options) const override {
        last_argv = argv;
        last_options = options;
        sovereign::platform::ProcessResult result;
        result.started = true;
        result.exit_code = 0;
        return result;
    }

    mutable std::vector<std::string> last_argv;
    mutable sovereign::platform::ProcessOptions last_options;
};

} // namespace

int main() {
    using namespace sovereign::platform;

    const auto unsupported = CreateUnsupportedProcessProvider();
    const auto unavailable = unsupported->Run({"true"});
    REQUIRE(!unavailable.started);
    REQUIRE(unavailable.error == "process_provider_unavailable");

    RecordingProcessProvider recording;
    ProcessOptions recorded_options;
    recorded_options.environment_policy = ProcessEnvironmentPolicy::ExplicitOnly;
    const auto recorded = recording.Run({"example", "literal argument"}, recorded_options);
    REQUIRE(recorded.Ok());
    REQUIRE(recording.last_argv.size() == 2);
    REQUIRE(recording.last_argv[1] == "literal argument");
    REQUIRE(recording.last_options.environment_policy == ProcessEnvironmentPolicy::ExplicitOnly);

#ifdef __linux__
    const auto native = CreateNativeProcessProvider();
    REQUIRE(native != nullptr);

    const auto marker = std::filesystem::temp_directory_path() /
        ("sovereign-process-injection-" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove(marker, ec);
    const std::string payload =
        "; touch " + marker.string() + "; $(touch " + marker.string() + ") 'quoted'";

    ProcessOptions capture;
    capture.capture_stdout = true;
    capture.timeout = std::chrono::seconds(5);
    const auto literal = native->Run({"printf", "%s", payload}, capture);
    REQUIRE(literal.Ok());
    REQUIRE(literal.stdout_data == payload);
    REQUIRE(!std::filesystem::exists(marker));

    ProcessOptions input = capture;
    input.stdin_data = "stdin-is-data-not-shell-code";
    const auto echoed = native->Run({"cat"}, input);
    REQUIRE(echoed.Ok());
    REQUIRE(echoed.stdout_data == input.stdin_data);

    ProcessOptions environment = capture;
    environment.environment.emplace_back("SOVEREIGN_PROCESS_TEST_VALUE", "argv-safe-value");
    const auto env_result = native->Run(
        {"printenv", "SOVEREIGN_PROCESS_TEST_VALUE"}, environment);
    REQUIRE(env_result.Ok());
    REQUIRE(env_result.stdout_data == "argv-safe-value\n");

    ProcessOptions missing_explicit_path = capture;
    missing_explicit_path.environment_policy = ProcessEnvironmentPolicy::ExplicitOnly;
    const auto path_required = native->Run({"printenv", "HOME"}, missing_explicit_path);
    REQUIRE(!path_required.started);
    REQUIRE(path_required.error == "process_executable_path_required_for_explicit_environment");

    ProcessOptions explicit_environment = capture;
    explicit_environment.environment_policy = ProcessEnvironmentPolicy::ExplicitOnly;
    const char* inherited_path = std::getenv("PATH");
    REQUIRE(inherited_path != nullptr);
    explicit_environment.environment.emplace_back("PATH", inherited_path);
    explicit_environment.environment.emplace_back(
        "SOVEREIGN_PROCESS_TEST_VALUE", "explicit-only-value");
    const auto explicit_value = native->Run(
        {"printenv", "SOVEREIGN_PROCESS_TEST_VALUE"}, explicit_environment);
    REQUIRE(explicit_value.Ok());
    REQUIRE(explicit_value.stdout_data == "explicit-only-value\n");
    const auto inherited_home = native->Run({"printenv", "HOME"}, explicit_environment);
    REQUIRE(inherited_home.started);
    REQUIRE(inherited_home.exit_code != 0);
    REQUIRE(inherited_home.stdout_data.empty());

    ProcessOptions duplicate_environment = capture;
    duplicate_environment.environment.emplace_back("SOVEREIGN_DUPLICATE", "one");
    duplicate_environment.environment.emplace_back("SOVEREIGN_DUPLICATE", "two");
    const auto duplicate = native->Run({"true"}, duplicate_environment);
    REQUIRE(!duplicate.started);
    REQUIRE(duplicate.error == "duplicate_process_environment_override");

    ProcessOptions timeout;
    timeout.timeout = std::chrono::milliseconds(100);
    const auto expired = native->Run({"sleep", "2"}, timeout);
    REQUIRE(expired.started);
    REQUIRE(expired.timed_out);
    REQUIRE(!expired.Ok());

    ProcessOptions bounded = capture;
    bounded.max_stdout_bytes = 4;
    const auto limited = native->Run({"printf", "%s", "123456789"}, bounded);
    REQUIRE(limited.started);
    REQUIRE(limited.output_limit_exceeded);
    REQUIRE(!limited.Ok());

    const auto missing = native->Run({"sovereign-command-that-does-not-exist"});
    REQUIRE(!missing.started);
    REQUIRE(!missing.error.empty());
#else
    const auto native = CreateNativeProcessProvider();
    const auto unavailable_native = native->Run({"true"});
    REQUIRE(!unavailable_native.started);
    REQUIRE(unavailable_native.error == "process_provider_unavailable");
#endif

    return 0;
}
