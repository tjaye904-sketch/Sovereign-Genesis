add_executable(sovereign-owner-trusted-device owner_trusted_device.cpp)
target_link_libraries(sovereign-owner-trusted-device PRIVATE OpenSSL::Crypto)
target_compile_features(sovereign-owner-trusted-device PRIVATE cxx_std_23)
target_compile_options(sovereign-owner-trusted-device PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(sovereign-cli main.cpp)
target_link_libraries(
sovereign-cli PRIVATE sovereign_product OpenSSL::Crypto
    sovereign_os_runtime sovereign_diagnostics sovereign_http sovereign_platform)
target_compile_features(sovereign-cli PRIVATE cxx_std_23)
target_compile_options(sovereign-cli PRIVATE -Wall -Wextra -Wpedantic)

target_link_libraries(sovereign-cli PRIVATE sovereign_secrets
        sovereign_capability
        sovereign_node
        sovereign_federation)
