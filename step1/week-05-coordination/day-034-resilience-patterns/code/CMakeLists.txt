cmake_minimum_required(VERSION 3.20)

project(archdesign_day034 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day34_resilience STATIC
    src/retry_policy.cpp
    src/circuit_breaker.cpp
    src/bulkhead.cpp
    src/resilient_caller.cpp
)
target_include_directories(day34_resilience PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(resilience_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_resilience.cpp
)
target_link_libraries(resilience_demo PRIVATE day34_resilience)
target_include_directories(resilience_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day34_resilience PRIVATE /W4 /permissive-)
    target_compile_options(resilience_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day34_resilience PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(resilience_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY34_TEST_CASES
    deadline_propagation_chain
    deadline_clamps_child_timeout
    backoff_exponential_and_cap
    backoff_full_jitter_spread
    retry_idempotency_guard
    retry_respects_deadline
    retry_budget_caps_storm
    cb_closed_to_open
    cb_slow_call_trips
    cb_open_fast_fail_and_half_open
    cb_half_open_recover_and_reopen
    bulkhead_isolation
    retry_storm_comparison
    end_to_end
)

foreach(case IN LISTS DAY34_TEST_CASES)
    add_test(NAME resilience_${case} COMMAND resilience_demo --case ${case})
endforeach()
