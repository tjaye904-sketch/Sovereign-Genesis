add_library(sovereign_memory src/memory.cpp)
target_include_directories(sovereign_memory PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(sovereign_memory PUBLIC cxx_std_23)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sovereign_memory PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
endif()

if(BUILD_TESTING)
    add_executable(memory_tests
        tests/memory_tests.cpp
        tests/support/evidence_verifier_fixture.cpp)
    target_include_directories(memory_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/support)
    target_compile_definitions(memory_tests PRIVATE SOVEREIGN_MEMORY_TESTING=1)
    target_link_libraries(memory_tests PRIVATE sovereign_memory)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(memory_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    endif()
    add_test(NAME memory_tests COMMAND memory_tests)
endif()
