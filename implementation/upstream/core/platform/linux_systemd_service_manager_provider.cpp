#include "service_manager_provider.hpp"

#include <charconv>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace sovereign::platform {
namespace {

bool IsSafeServiceUnitName(const std::string& unit) {
    constexpr std::string_view suffix = ".service";
    if (unit.size() <= suffix.size() || unit.size() > 255 ||
        unit.compare(unit.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return false;
    }

    const auto stem = std::string_view(unit).substr(0, unit.size() - suffix.size());
    if (stem.empty() || stem.front() == '-') {
        return false;
    }

    for (const unsigned char value : stem) {
        const bool allowed =
            (value >= 'a' && value <= 'z') ||
            (value >= 'A' && value <= 'Z') ||
            (value >= '0' && value <= '9') ||
            value == '_' || value == '-' || value == '.' ||
            value == '@' || value == ':';
        if (!allowed) {
            return false;
        }
    }
    return true;
}

ProcessOptions BuildSystemdProcessOptions(const SystemdServiceManagerConfig& config) {
    ProcessOptions options;
    options.timeout = config.timeout;
    options.capture_stdout = true;
    options.max_stdout_bytes = config.max_output_bytes;
    options.environment_policy = ProcessEnvironmentPolicy::ExplicitOnly;
    options.environment.emplace_back("PATH", config.search_path);
    options.environment.emplace_back("LANG", "C");
    options.environment.emplace_back("LC_ALL", "C");
    return options;
}

std::string ProcessFailure(const ProcessResult& process, std::string_view operation) {
    if (!process.started) {
        return "systemctl_process_start_failed";
    }
    if (process.timed_out) {
        return "systemctl_command_timed_out";
    }
    if (process.output_limit_exceeded) {
        return "systemctl_output_limit_exceeded";
    }
    if (process.exit_code != 0) {
        return std::string(operation) + "_failed_exit_code_" +
            std::to_string(process.exit_code);
    }
    return {};
}

bool ParseSystemdProperties(const std::string& output, ServiceUnitStatus& status) {
    std::size_t offset = 0;
    while (offset < output.size()) {
        const auto end = output.find('\n', offset);
        const auto line = std::string_view(output).substr(
            offset, end == std::string::npos ? std::string::npos : end - offset);
        offset = end == std::string::npos ? output.size() : end + 1;
        if (line.empty()) {
            continue;
        }

        const auto equals = line.find('=');
        if (equals == std::string_view::npos) {
            status.error = "systemd_status_malformed_line";
            return false;
        }

        const auto key = line.substr(0, equals);
        const auto value = line.substr(equals + 1);
        if (key == "LoadState") {
            status.load_state.assign(value);
        } else if (key == "ActiveState") {
            status.active_state.assign(value);
        } else if (key == "SubState") {
            status.sub_state.assign(value);
        } else if (key == "UnitFileState") {
            status.unit_file_state.assign(value);
        } else if (key == "Result") {
            status.result.assign(value);
        } else if (key == "MainPID") {
            if (value.empty()) {
                status.main_pid = 0;
            } else {
                const auto parsed = std::from_chars(
                    value.data(), value.data() + value.size(), status.main_pid);
                if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
                    status.error = "systemd_status_invalid_main_pid";
                    return false;
                }
            }
        }
    }

    if (status.load_state.empty() || status.active_state.empty()) {
        status.error = "systemd_status_missing_required_fields";
        return false;
    }

    status.found = status.load_state != "not-found";
    status.active = status.active_state == "active";
    if (!status.found) {
        status.error = "systemd_unit_not_found";
    }
    return true;
}

class LinuxSystemdServiceManagerProvider final : public ServiceManagerProvider {
public:
    LinuxSystemdServiceManagerProvider(
        std::shared_ptr<const ProcessProvider> process_provider,
        SystemdServiceManagerConfig config)
        : process_provider_(process_provider ? std::move(process_provider) :
              CreateNativeProcessProvider()),
          config_(std::move(config)),
          config_valid_(!config_.executable.empty() &&
              config_.executable.find('\0') == std::string::npos &&
              !config_.search_path.empty() &&
              config_.search_path.find('\0') == std::string::npos &&
              config_.timeout.count() > 0 &&
              config_.max_output_bytes > 0) {}

    [[nodiscard]] ServiceUnitStatus Inspect(const std::string& unit) const override {
        ServiceUnitStatus status;
        if (!config_valid_) {
            status.error = "systemd_provider_invalid_config";
            return status;
        }
        if (!IsSafeServiceUnitName(unit)) {
            status.error = "service_manager_invalid_unit_name";
            return status;
        }

        const std::vector<std::string> argv{
            config_.executable,
            "--system",
            "--no-pager",
            "show",
            "--property=LoadState",
            "--property=ActiveState",
            "--property=SubState",
            "--property=UnitFileState",
            "--property=MainPID",
            "--property=Result",
            unit
        };
        const auto process = process_provider_->Run(argv, BuildSystemdProcessOptions(config_));
        status.error = ProcessFailure(process, "systemctl_inspect");
        if (!status.error.empty()) {
            return status;
        }
        static_cast<void>(ParseSystemdProperties(process.stdout_data, status));
        return status;
    }

    [[nodiscard]] ServiceManagerOperationResult Apply(
        ServiceManagerAction action,
        const std::string& unit) const override {
        ServiceManagerOperationResult result;
        if (!config_valid_) {
            result.error = "systemd_provider_invalid_config";
            return result;
        }
        if (!IsSafeServiceUnitName(unit)) {
            result.error = "service_manager_invalid_unit_name";
            return result;
        }

        std::string action_name;
        switch (action) {
            case ServiceManagerAction::Start: action_name = "start"; break;
            case ServiceManagerAction::Stop: action_name = "stop"; break;
            case ServiceManagerAction::Restart: action_name = "restart"; break;
            case ServiceManagerAction::Enable: action_name = "enable"; break;
            case ServiceManagerAction::Disable: action_name = "disable"; break;
            default:
                result.error = "service_manager_unsupported_action";
                return result;
        }

        const std::vector<std::string> argv{
            config_.executable, "--system", action_name, unit
        };
        const auto process = process_provider_->Run(argv, BuildSystemdProcessOptions(config_));
        result.exit_code = process.exit_code;
        result.outcome_unknown = process.started && !process.Ok();
        result.error = ProcessFailure(process, "systemctl_action");
        if (!result.error.empty()) {
            return result;
        }

        result.completed = true;
        result.exit_code = process.exit_code;
        return result;
    }

private:
    std::shared_ptr<const ProcessProvider> process_provider_;
    SystemdServiceManagerConfig config_;
    bool config_valid_{false};
};

} // namespace

std::shared_ptr<const ServiceManagerProvider> CreateNativeServiceManagerProvider(
    std::shared_ptr<const ProcessProvider> process_provider,
    SystemdServiceManagerConfig config) {
    return std::make_shared<LinuxSystemdServiceManagerProvider>(
        std::move(process_provider), std::move(config));
}

} // namespace sovereign::platform
