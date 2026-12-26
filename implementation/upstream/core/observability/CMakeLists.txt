add_library(sovereign_observability
    metric_store.cpp
    host_resource_metric_collector.cpp
)
target_include_directories(sovereign_observability PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(sovereign_observability PUBLIC cxx_std_23)
target_link_libraries(sovereign_observability PUBLIC sovereign_platform)
target_compile_options(sovereign_observability PRIVATE
    -Wall -Wextra -Wpedantic -Werror)
