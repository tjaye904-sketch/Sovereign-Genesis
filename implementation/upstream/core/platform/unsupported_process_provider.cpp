#include "process_provider.hpp"

namespace sovereign::platform {

std::shared_ptr<const ProcessProvider> CreateNativeProcessProvider() {
    return CreateUnsupportedProcessProvider();
}

} // namespace sovereign::platform
