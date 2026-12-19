cmake_minimum_required(VERSION 3.16)
project(day038_resource_warming LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day038_resource_warming is configured for Linux / WSL2")
endif()

add_executable(day038_resource_warming
    main.cpp
    warming_manager.cpp
    warming_scenarios.cpp
)

target_compile_features(day038_resource_warming PRIVATE cxx_std_20)
set_target_properties(day038_resource_warming PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day038_resource_warming PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day038_listener_warming_waits_rds COMMAND day038_resource_warming listener-warming)
add_test(NAME day038_cluster_warming_waits_eds COMMAND day038_resource_warming cluster-warming)
add_test(NAME day038_warming_timeout_keeps_active COMMAND day038_resource_warming warming-timeout)
