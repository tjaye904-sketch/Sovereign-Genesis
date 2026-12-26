add_library(sovereign_presence
    visual_activity_detector.cpp
    presence_greeting_policy.cpp
    owner_face_presence_policy.cpp
)

target_include_directories(sovereign_presence PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/identity
    ${CMAKE_SOURCE_DIR}/core/common
)

target_compile_features(sovereign_presence PUBLIC cxx_std_23)
target_compile_options(sovereign_presence PRIVATE -Wall -Wextra -Wpedantic)
