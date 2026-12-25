cmake_minimum_required(VERSION 3.20)

project(archdesign_day049 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day49_service STATIC
    src/telemetry.cpp
    src/admission.cpp
    src/service.cpp
)
target_include_directories(day49_service PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(service_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_service.cpp
)
target_link_libraries(service_demo PRIVATE day49_service)
target_include_directories(service_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day49_service PRIVATE /W4 /permissive-)
    target_compile_options(service_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day49_service PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(service_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY49_TEST_CASES
    basic_request_and_correlation
    w3c_traceparent_propagation
    structured_log_redacts_pii
    prometheus_red_metrics_and_scrape
    tail_sampling_keeps_errors_and_slow
    plugin_chain_auth_short_circuit
    plugin_fault_isolation_fail_open_and_closed
    adaptive_overload_sheds_low_priority
    adaptive_limit_shrinks_on_high_latency
    shutdown_probes_and_prestop
    shutdown_draining_rejects_and_completes
    shutdown_deadline_aborts_and_runs_lifo_hooks
    cardinality_safe_route_metrics
    end_to_end_chaos
)

foreach(case IN LISTS DAY49_TEST_CASES)
    add_test(NAME svc49_${case} COMMAND service_demo --case ${case})
endforeach()
