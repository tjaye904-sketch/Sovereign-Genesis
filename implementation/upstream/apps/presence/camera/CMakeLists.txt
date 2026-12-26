cmake_minimum_required(VERSION 3.24)
project(sovereign_camera_portal_probe LANGUAGES CXX)

find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBPORTAL REQUIRED IMPORTED_TARGET libportal)
pkg_check_modules(OPENSSL REQUIRED IMPORTED_TARGET openssl)
pkg_check_modules(GSTREAMER REQUIRED IMPORTED_TARGET
    gstreamer-1.0
    gstreamer-app-1.0
)

add_executable(sovereign-camera-portal
    camera_portal_probe.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/presence/visual_activity_detector.cpp)
target_include_directories(sovereign-camera-portal PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/presence)
target_compile_features(sovereign-camera-portal PRIVATE cxx_std_20)
target_link_libraries(sovereign-camera-portal PRIVATE
    PkgConfig::LIBPORTAL
    PkgConfig::GSTREAMER
    PkgConfig::OPENSSL
)
target_compile_options(sovereign-camera-portal PRIVATE
    -Wall -Wextra -Wpedantic -Werror
)
install(TARGETS sovereign-camera-portal RUNTIME DESTINATION bin)


enable_testing()
find_program(BASH_EXECUTABLE bash REQUIRED)
add_test(
    NAME sovereign_camera_portal_gate_smoke
    COMMAND ${BASH_EXECUTABLE}
        ${CMAKE_SOURCE_DIR}/../../../testing/scripts/camera_portal_gate_test.sh
        $<TARGET_FILE:sovereign-camera-portal>
)
set_tests_properties(sovereign_camera_portal_gate_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "CAMERA_PORTAL_GATE_OK")

add_test(
    NAME sovereign_owner_face_ipc_boundary_smoke
    COMMAND ${BASH_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/../../../testing/scripts/owner_face_ipc_boundary_test.sh
        ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
set_tests_properties(sovereign_owner_face_ipc_boundary_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "OWNER_FACE_IPC_BOUNDARY_OK")
