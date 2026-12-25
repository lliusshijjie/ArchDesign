cmake_minimum_required(VERSION 3.20)

project(archdesign_day044 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day44_metrics STATIC
    src/metrics.cpp
    src/registry.cpp
)
target_include_directories(day44_metrics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(metrics_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_metrics.cpp
)
target_link_libraries(metrics_demo PRIVATE day44_metrics)
target_include_directories(metrics_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day44_metrics PRIVATE /W4 /permissive-)
    target_compile_options(metrics_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day44_metrics PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(metrics_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY44_TEST_CASES
    counter_monotonic_and_rate
    counter_reset_handling
    gauge_inc_dec_set
    histogram_cumulative_buckets
    histogram_quantile_p50_p95_p99
    histogram_quantile_edge_cases
    histogram_merge_across_instances
    histogram_exemplar_attached
    labels_canonical_ordering
    cardinality_guard_caps_series
    prometheus_text_exposition
    red_metrics_helper
    histogram_bucket_error_bounds
    end_to_end
)

foreach(case IN LISTS DAY44_TEST_CASES)
    add_test(NAME prom_${case} COMMAND metrics_demo --case ${case})
endforeach()
