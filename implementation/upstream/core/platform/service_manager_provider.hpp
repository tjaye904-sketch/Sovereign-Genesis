#pragma once

#include "process_provider.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace sovereign::platform {

enum class ServiceManagerAction : std::uint8_t {
    Start = 0,
    Stop,
    Restart,
    Enable,
    Disable
};

struct ServiceUnitStatus {
    bool supported{true};
    bool found{false};
    bool active{false};
    std::string load_state;
    std::string active_state;
    std::string sub_state;
    std::string unit_file_state;
    std::string result;
    std::uint64_t main_pid{0};
    std::string error;
};

struct ServiceManagerOperationResult {
    bool supported{true};
    bool completed{false};
    // True when the client observed an error after dispatch and the host-side
    // manager may still have applied or be applying the requested operation.
    bool outcome_unknown{false};
    int exit_code{-1};
    std::string error;
};

struct SystemdServiceManagerConfig {
    std::string executable{"systemctl"};
    std::string search_path{"/run/current-system/sw/bin:/usr/bin:/bin"};
    std::chrono::milliseconds timeout{10000};
    std::size_t max_output_bytes{32 * 1024};
};

// Host service-manager operations are a platform capability. Callers must
// enforce Sovereign governance/owner approval before invoking Apply(); this
// provider never grants authority or changes the in-process service graph.
class ServiceManagerProvider {
public:
    virtual ~ServiceManagerProvider() = default;

    [[nodiscard]] virtual ServiceUnitStatus Inspect(
        const std::string& unit) const = 0;

    [[nodiscard]] virtual ServiceManagerOperationResult Apply(
        ServiceManagerAction action,
        const std::string& unit) const = 0;
};

[[nodiscard]] std::shared_ptr<const ServiceManagerProvider>
CreateNativeServiceManagerProvider(
    std::shared_ptr<const ProcessProvider> process_provider = {},
    SystemdServiceManagerConfig config = {});

[[nodiscard]] std::shared_ptr<const ServiceManagerProvider>
CreateUnsupportedServiceManagerProvider();

} // namespace sovereign::platform
