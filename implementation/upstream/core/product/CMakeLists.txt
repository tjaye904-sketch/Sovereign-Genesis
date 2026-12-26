add_library(
    # ensure api_gateway.cpp
sovereign_product STATIC sovereign_host.cpp
    adapter_dispatch_coordinator.cpp
    adapter_registry_capability_discovery.cpp
    execution_reconciliation_service.cpp
    api_gateway.cpp external_gateway.cpp desktop_operator.cpp purpose_runtime.cpp native_interaction_audit_sink.cpp)
target_include_directories(sovereign_product PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(sovereign_product PUBLIC cxx_std_23)
target_link_libraries(
    sovereign_product
    PUBLIC
        sovereign_audit
        sovereign_goals
        sovereign_briefing
        sovereign_agent
        sovereign_semantic
        sovereign_domain
        sovereign_identity
        sovereign_governance
    sovereign_capability
        sovereign_node
        sovereign_policy
        sovereign_memory
        sovereign_workspace
        sovereign_archive
        sovereign_sync
        sovereign_model_router
        sovereign_cognitive
        sovereign_executor
        sovereign_workspace_runtime
        sovereign_adapter_registry
        sovereign_platform
        sovereign_crypto
        sovereign_http
)
target_compile_options(sovereign_product PRIVATE -Wall -Wextra -Wpedantic)
