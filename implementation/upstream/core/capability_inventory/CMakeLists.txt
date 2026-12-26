add_library(sovereign_capability_inventory
    capability_inventory.cpp
)
target_include_directories(sovereign_capability_inventory PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(sovereign_capability_inventory PUBLIC cxx_std_23)
target_link_libraries(sovereign_capability_inventory PUBLIC
    sovereign_capability
    sovereign_workspace
    sovereign_adapter_registry
)
target_compile_options(sovereign_capability_inventory PRIVATE
    -Wall -Wextra -Wpedantic -Werror)
