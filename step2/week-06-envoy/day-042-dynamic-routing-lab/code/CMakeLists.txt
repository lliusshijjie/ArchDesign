cmake_minimum_required(VERSION 3.16)
project(day042_dynamic_routing_lab LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day042_dynamic_routing_lab is configured for Linux / WSL2")
endif()

add_executable(day042_dynamic_routing_lab
    main.cpp
    xds_sync_agent.cpp
    endpoint_pool.cpp
    outlier_monitor.cpp
    overload_guard.cpp
    dynamic_proxy.cpp
    review_scenarios.cpp
)

target_compile_features(day042_dynamic_routing_lab PRIVATE cxx_std_20)
set_target_properties(day042_dynamic_routing_lab PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day042_dynamic_routing_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day042_valid_update_and_warming COMMAND day042_dynamic_routing_lab valid-warming)
add_test(NAME day042_bad_config_nack_isolation COMMAND day042_dynamic_routing_lab bad-config-nack)
add_test(NAME day042_endpoint_drain_and_outlier COMMAND day042_dynamic_routing_lab drain-and-outlier)
add_test(NAME day042_overload_shed_and_recovery COMMAND day042_dynamic_routing_lab overload-recovery)
