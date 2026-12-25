cmake_minimum_required(VERSION 3.20)

project(archdesign_day046 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day46_backpressure STATIC
    src/reactive_stream.cpp
    src/shedding_queue.cpp
    src/adaptive_limiter.cpp
)
target_include_directories(day46_backpressure PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(backpressure_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_backpressure.cpp
)
target_link_libraries(backpressure_demo PRIVATE day46_backpressure)
target_include_directories(backpressure_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day46_backpressure PRIVATE /W4 /permissive-)
    target_compile_options(backpressure_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day46_backpressure PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(backpressure_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY46_TEST_CASES
    reactive_demand_bounds_delivery
    reactive_incremental_demand_and_complete
    bounded_queue_drop_tail
    bounded_queue_drop_head
    priority_shedding_protects_critical
    deadline_expiry_sheds_doomed_work
    codel_passes_transient_burst
    codel_sheds_standing_queue
    vegas_increases_limit_when_healthy
    vegas_decreases_limit_on_queueing
    gradient_limiter_tracks_rtt_ratio
    limiter_rejects_above_concurrency
    littles_law_overload_protection
    end_to_end
)

foreach(case IN LISTS DAY46_TEST_CASES)
    add_test(NAME bp_${case} COMMAND backpressure_demo --case ${case})
endforeach()
