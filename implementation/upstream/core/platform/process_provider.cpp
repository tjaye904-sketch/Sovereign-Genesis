#include "process_provider.hpp"

namespace sovereign::platform {
namespace {

class UnsupportedProcessProvider final : public ProcessProvider {
public:
    [[nodiscard]] ProcessResult Run(
        const std::vector<std::string>&,
        const ProcessOptions&) const override {
        ProcessResult result;
        result.error = "process_provider_unavailable";
        return result;
    }
};

} // namespace

std::shared_ptr<const ProcessProvider> CreateUnsupportedProcessProvider() {
    return std::make_shared<UnsupportedProcessProvider>();
}

} // namespace sovereign::platform
