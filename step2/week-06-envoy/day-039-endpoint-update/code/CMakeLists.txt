cmake_minimum_required(VERSION 3.16)
project(day039_endpoint_update LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day039_endpoint_update is configured for Linux / WSL2")
endif()

add_executable(day039_endpoint_update
    main.cpp
    load_balancer.cpp
    endpoint_manager.cpp
    lb_scenarios.cpp
)

target_compile_features(day039_endpoint_update PRIVATE cxx_std_20)
set_target_properties(day039_endpoint_update PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day039_endpoint_update PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day039_remove_endpoint_drain COMMAND day039_endpoint_update remove-endpoint-drain)
add_test(NAME day039_weighted_round_robin COMMAND day039_endpoint_update weighted-round-robin)
add_test(NAME day039_least_request_skew COMMAND day039_endpoint_update least-request-skew)
