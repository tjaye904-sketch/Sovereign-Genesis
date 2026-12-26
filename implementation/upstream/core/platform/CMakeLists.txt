add_library(sovereign_platform STATIC)
target_link_libraries(sovereign_platform PUBLIC sovereign_adapters)
target_sources(sovereign_platform PRIVATE process_provider.cpp service_manager_provider.cpp)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(
        sovereign_platform
        PRIVATE
            linux_host_resources.cpp
            linux_host_identity.cpp
            linux_workspace_storage_security.cpp
            linux_process_provider.cpp
            linux_systemd_service_manager_provider.cpp
    )
else()
    target_sources(
        sovereign_platform
        PRIVATE
            unsupported_host_resources.cpp
            unsupported_host_identity.cpp
            unsupported_workspace_storage_security.cpp
            unsupported_process_provider.cpp
            unsupported_service_manager_provider.cpp
    )
endif()

target_include_directories(
    sovereign_platform
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_features(sovereign_platform PUBLIC cxx_std_23)

target_compile_options(
    sovereign_platform
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)
