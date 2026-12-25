cmake_minimum_required(VERSION 3.20)

project(archdesign_day052 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day52_perf STATIC
    src/latency_stats.cpp
    src/load_gen.cpp
    src/profiler.cpp
    src/queue_model.cpp
)
target_include_directories(day52_perf PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(perf_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_perf.cpp
)
target_link_libraries(perf_demo PRIVATE day52_perf)
target_include_directories(perf_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day52_perf PRIVATE /W4 /permissive-)
    target_compile_options(perf_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day52_perf PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(perf_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY52_TEST_CASES
    latency_exact_percentiles
    hdr_histogram_accuracy_bounds
    coordinated_omission_hides_stall
    open_loop_exposes_true_tail_latency
    coordinated_omission_no_stall_matches
    profiler_self_vs_inclusive_time
    profiler_flamegraph_folded_export
    use_method_flags_saturated_resource
    use_method_healthy_resource_passes
    mm1_queueing_formula_accuracy
    mm1_utilization_hockey_stick
    mm1_overloaded_unstable
    ab_benchmark_warmup_and_speedup
    end_to_end
)

foreach(case IN LISTS DAY52_TEST_CASES)
    add_test(NAME perf_${case} COMMAND perf_demo --case ${case})
endforeach()
