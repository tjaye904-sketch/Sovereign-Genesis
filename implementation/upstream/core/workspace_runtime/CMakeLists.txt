add_library(sovereign_workspace_runtime STATIC
    workspace_runtime_provider.cpp
    provider_persistence.cpp
    workspace_runtime_coordinator.cpp
    workspace_runtime_trust_manager.cpp
    provider_session_authority.cpp
    hybrid_runtime_supervisor.cpp
    provider_signing_key_store.cpp
    provider_bootstrap_gate.cpp
)

target_include_directories(sovereign_workspace_runtime
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
)

if(TARGET SQLite3::SQLite3)
    set(SOVEREIGN_SQLITE_TARGET SQLite3::SQLite3)
elseif(TARGET SQLite::SQLite3)
    set(SOVEREIGN_SQLITE_TARGET SQLite::SQLite3)
else()
    message(FATAL_ERROR "FindSQLite3 did not define a supported imported target")
endif()

target_link_libraries(sovereign_workspace_runtime
    PUBLIC OpenSSL::Crypto sovereign_crypto ${SOVEREIGN_SQLITE_TARGET} sovereign_governance sovereign_capability sovereign_audit sovereign_platform sovereign_adapters
)

target_compile_features(sovereign_workspace_runtime PUBLIC cxx_std_23)

target_compile_options(sovereign_workspace_runtime PRIVATE -Wall -Wextra -Wpedantic)
