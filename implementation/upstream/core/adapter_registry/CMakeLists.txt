add_library(sovereign_adapter_registry STATIC
    adapter_trust_store.cpp
    adapter_trust_manager.cpp
    adapter_discovery.cpp
)

target_include_directories(
    sovereign_adapter_registry
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_features(sovereign_adapter_registry PUBLIC cxx_std_23)

if(TARGET SQLite3::SQLite3)
    set(SOVEREIGN_ADAPTER_SQLITE_TARGET SQLite3::SQLite3)
elseif(TARGET SQLite::SQLite3)
    set(SOVEREIGN_ADAPTER_SQLITE_TARGET SQLite::SQLite3)
else()
    message(FATAL_ERROR "FindSQLite3 did not define a supported imported target")
endif()

target_link_libraries(
    sovereign_adapter_registry
    PUBLIC
        sovereign_adapters
        sovereign_governance
        sovereign_capability
        sovereign_audit
        sovereign_observability
        ${SOVEREIGN_ADAPTER_SQLITE_TARGET}
        OpenSSL::Crypto
)

target_compile_options(
    sovereign_adapter_registry
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)
