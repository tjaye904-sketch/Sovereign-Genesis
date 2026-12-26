#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sovereign::platform {

enum class ProcessEnvironmentPolicy {
    // Preserve the caller environment and apply the explicit overrides.
    InheritAndOverride,
    // Pass only the explicitly supplied environment entries to the child.
    ExplicitOnly
};

struct ProcessOptions {
    std::chrono::milliseconds timeout{30000};
    bool capture_stdout{false};
    bool inherit_output{false};
    bool inherit_stdin{false};
    std::size_t max_stdout_bytes{8 * 1024 * 1024};
    std::string stdin_data;
    std::vector<std::pair<std::string, std::string>> environment;
    ProcessEnvironmentPolicy environment_policy{
        ProcessEnvironmentPolicy::InheritAndOverride};
};

struct ProcessResult {
    bool started{false};
    bool timed_out{false};
    bool output_limit_exceeded{false};
    int exit_code{-1};
    std::string stdout_data;
    std::string error;

    bool Ok() const noexcept {
        return started && !timed_out && !output_limit_exceeded && exit_code == 0;
    }
};

// Host process execution is a platform capability, not a common-kernel service.
// Implementations must preserve argv-only dispatch and typed failure outcomes.
class ProcessProvider {
public:
    virtual ~ProcessProvider() = default;
    [[nodiscard]] virtual ProcessResult Run(
        const std::vector<std::string>& argv,
        const ProcessOptions& options = {}) const = 0;
};

// Linux is the initial native provider. Other hosts return an explicit
// unavailable provider until their native lifecycle/I/O semantics are tested.
[[nodiscard]] std::shared_ptr<const ProcessProvider>
CreateNativeProcessProvider();

[[nodiscard]] std::shared_ptr<const ProcessProvider>
CreateUnsupportedProcessProvider();

} // namespace sovereign::platform
