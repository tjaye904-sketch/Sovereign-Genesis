add_library(sovereign_executor STATIC
    action_executor.cpp
    sqlite_execution_replay_ledger.cpp
)
target_include_directories(sovereign_executor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(sovereign_executor PUBLIC cxx_std_23)

if(TARGET SQLite3::SQLite3)
    target_link_libraries(sovereign_executor
        PUBLIC sovereign_cognitive sovereign_policy sovereign_observability SQLite3::SQLite3)
elseif(TARGET SQLite::SQLite3)
    target_link_libraries(sovereign_executor
        PUBLIC sovereign_cognitive sovereign_policy sovereign_observability SQLite::SQLite3)
else()
    message(FATAL_ERROR "FindSQLite3 did not define a supported imported target")
endif()

target_compile_options(sovereign_executor PRIVATE -Wall -Wextra -Wpedantic)
