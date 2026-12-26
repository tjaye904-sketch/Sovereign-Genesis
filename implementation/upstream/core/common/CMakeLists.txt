# Header-only common kernel types plus audited process/HTTP boundaries.
add_library(sovereign_common INTERFACE)
target_include_directories(sovereign_common INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(sovereign_common INTERFACE cxx_std_23)

add_library(sovereign_crypto STATIC secure_random.cpp)
target_include_directories(sovereign_crypto PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(sovereign_crypto PUBLIC cxx_std_23)
target_link_libraries(sovereign_crypto PUBLIC OpenSSL::Crypto)
target_compile_options(sovereign_crypto PRIVATE -Wall -Wextra -Wpedantic)

find_package(CURL REQUIRED)
add_compile_options("-I${CURL_INCLUDE_DIR}")

add_library(sovereign_http STATIC http_client.cpp)
target_include_directories(sovereign_http PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(sovereign_http PUBLIC cxx_std_23)
target_link_libraries(sovereign_http PUBLIC CURL::libcurl sovereign_common)
target_compile_options(sovereign_http PRIVATE -Wall -Wextra -Wpedantic)
