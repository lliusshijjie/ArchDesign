cmake_minimum_required(VERSION 3.16)
project(day027_retry_commit_boundary LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day027_retry_commit_boundary is configured for Linux / WSL2")
endif()

add_executable(day027_retry_commit_boundary
    main.cpp
    retry_engine.cpp
    retry_scenarios.cpp
)

target_compile_features(day027_retry_commit_boundary PRIVATE cxx_std_20)
set_target_properties(day027_retry_commit_boundary PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day027_retry_commit_boundary PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day027_pre_vs_post_header_commit COMMAND day027_retry_commit_boundary header-commit)
add_test(NAME day027_buffer_overflow_and_pushback COMMAND day027_retry_commit_boundary buffer-and-pushback)
add_test(NAME day027_throttle_bucket_protection COMMAND day027_retry_commit_boundary retry-throttle)
