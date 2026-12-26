#include "service_manager_provider.hpp"

namespace sovereign::platform {
namespace {

class UnsupportedServiceManagerProvider final : public ServiceManagerProvider {
public:
    [[nodiscard]] ServiceUnitStatus Inspect(const std::string&) const override {
        ServiceUnitStatus status;
        status.supported = false;
        status.error = "service_manager_provider_unavailable";
        return status;
    }

    [[nodiscard]] ServiceManagerOperationResult Apply(
        ServiceManagerAction,
        const std::string&) const override {
        ServiceManagerOperationResult result;
        result.supported = false;
        result.error = "service_manager_provider_unavailable";
        return result;
    }
};

} // namespace

std::shared_ptr<const ServiceManagerProvider>
CreateUnsupportedServiceManagerProvider() {
    return std::make_shared<UnsupportedServiceManagerProvider>();
}

} // namespace sovereign::platform
