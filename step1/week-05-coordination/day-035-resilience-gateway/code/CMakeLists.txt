cmake_minimum_required(VERSION 3.20)

project(archdesign_day035 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day35_gateway STATIC
    src/upstream_pool.cpp
    src/protection.cpp
    src/gateway.cpp
)
target_include_directories(day35_gateway PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(gateway_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_gateway.cpp
)
target_link_libraries(gateway_demo PRIVATE day35_gateway)
target_include_directories(gateway_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day35_gateway PRIVATE /W4 /permissive-)
    target_compile_options(gateway_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day35_gateway PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(gateway_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY35_TEST_CASES
    basic_routing_and_metrics
    config_epoch_fencing
    tenant_rate_limiting
    single_node_grey_failure_healed
    idempotent_payment_no_double_charge
    non_idempotent_no_blind_retry
    deadline_short_circuits_retry
    bulkhead_isolates_slow_service
    circuit_breaker_trips_and_recovers
    retry_budget_prevents_storm
    fallback_static_default
    fallback_stale_cache
    fallback_fail_fast_critical
    end_to_end_chaos
)

foreach(case IN LISTS DAY35_TEST_CASES)
    add_test(NAME gateway_${case} COMMAND gateway_demo --case ${case})
endforeach()
