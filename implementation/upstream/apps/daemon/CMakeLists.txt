add_executable(sovereign-daemon main.cpp runtime_provider_bootstrap.cpp runtime_provider_control_socket.cpp runtime_provider_activation.cpp mission_control_control.cpp presence_chat_service.cpp)
target_link_libraries(sovereign-daemon PRIVATE sovereign_product sovereign_os_runtime sovereign_diagnostics sovereign_presence)
target_include_directories(sovereign-daemon PRIVATE
    ${CMAKE_SOURCE_DIR}/core/os_runtime
    ${CMAKE_SOURCE_DIR}/core/workspace_runtime)
target_compile_features(sovereign-daemon PRIVATE cxx_std_23)
target_compile_options(sovereign-daemon PRIVATE -Wall -Wextra -Wpedantic)
