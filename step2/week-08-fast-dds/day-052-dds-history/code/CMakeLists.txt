cmake_minimum_required(VERSION 3.16)
project(day052_dds_history LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day052_dds_history is configured for Linux / WSL2")
endif()

add_executable(day052_dds_history
    main.cpp
    writer_history.cpp
    reader_history.cpp
    history_scenarios.cpp
)

target_compile_features(day052_dds_history PRIVATE cxx_std_20)
set_target_properties(day052_dds_history PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day052_dds_history PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day052_keep_last_depth_eviction COMMAND day052_dds_history keep-last-eviction)
add_test(NAME day052_keep_all_resource_limit_block COMMAND day052_dds_history keep-all-limit)
add_test(NAME day052_slow_reader_cache_retention COMMAND day052_dds_history slow-reader-retention)
