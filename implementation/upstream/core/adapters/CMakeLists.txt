add_library(sovereign_adapters STATIC adapter_contract.cpp)
target_include_directories(
    sovereign_adapters
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_features(sovereign_adapters PUBLIC cxx_std_23)
target_link_libraries(sovereign_adapters PUBLIC OpenSSL::Crypto)
target_compile_options(
    sovereign_adapters
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)
