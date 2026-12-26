#include "service_manager_provider.hpp"

namespace sovereign::platform {

std::shared_ptr<const ServiceManagerProvider> CreateNativeServiceManagerProvider(
    std::shared_ptr<const ProcessProvider>,
    SystemdServiceManagerConfig) {
    return CreateUnsupportedServiceManagerProvider();
}

} // namespace sovereign::platform
