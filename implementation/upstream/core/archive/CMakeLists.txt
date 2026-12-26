find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(LibArchive REQUIRED)
add_compile_options("-I${LibArchive_INCLUDE_DIR}")

add_library(sovereign_archive STATIC archive_service.cpp secure_archive.cpp)
target_include_directories(sovereign_archive PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(sovereign_archive PUBLIC cxx_std_23)
target_link_libraries(sovereign_archive
    PUBLIC sovereign_common sovereign_crypto OpenSSL::Crypto LibArchive::LibArchive)
target_compile_options(sovereign_archive PRIVATE -Wall -Wextra -Wpedantic)

if(SOVEREIGN_BUILD_TESTS AND NOT WIN32)
  target_compile_definitions(sovereign_archive PRIVATE SOVEREIGN_ENABLE_TEST_HOOKS=1)
endif()
