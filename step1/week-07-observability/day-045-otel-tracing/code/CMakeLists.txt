cmake_minimum_required(VERSION 3.20)

project(archdesign_day045 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day45_tracing STATIC
    src/w3c_context.cpp
    src/tracer.cpp
    src/collector.cpp
)
target_include_directories(day45_tracing PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(tracing_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_tracing.cpp
)
target_link_libraries(tracing_demo PRIVATE day45_tracing)
target_include_directories(tracing_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day45_tracing PRIVATE /W4 /permissive-)
    target_compile_options(tracing_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day45_tracing PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(tracing_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY45_TEST_CASES
    w3c_parse_valid_traceparent
    w3c_reject_invalid_traceparent
    w3c_inject_extract_roundtrip
    root_and_child_span_lineage
    multi_service_rpc_propagation
    span_attributes_and_events
    head_sampler_ratio_deterministic
    head_sampler_parent_based
    tail_sampler_keeps_error_trace
    tail_sampler_keeps_slow_trace
    tail_sampler_decision_wait_window
    collector_memory_cap_evicts_oldest
    trace_tree_reconstruction_and_orphans
    end_to_end
)

foreach(case IN LISTS DAY45_TEST_CASES)
    add_test(NAME trace_${case} COMMAND tracing_demo --case ${case})
endforeach()
