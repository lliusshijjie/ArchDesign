cmake_minimum_required(VERSION 3.16)
project(day036_proxy_resource_model LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day036_proxy_resource_model is configured for Linux / WSL2")
endif()

add_executable(day036_proxy_resource_model
    main.cpp
    resource_registry.cpp
    request_router.cpp
    model_scenarios.cpp
)

target_compile_features(day036_proxy_resource_model PRIVATE cxx_std_20)
set_target_properties(day036_proxy_resource_model PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day036_proxy_resource_model PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day036_full_chain_trace COMMAND day036_proxy_resource_model full-chain-trace)
add_test(NAME day036_vhost_and_prefix_match COMMAND day036_proxy_resource_model vhost-and-prefix-match)
add_test(NAME day036_missing_resource_and_unhealthy COMMAND day036_proxy_resource_model missing-resource-and-unhealthy)
