cmake_minimum_required(VERSION 3.20)

project(archdesign_day042 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day42_leased_sched STATIC
    src/task_store.cpp
    src/scheduler.cpp
)
target_include_directories(day42_leased_sched PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(leased_sched_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_leased_sched.cpp
)
target_link_libraries(leased_sched_demo PRIVATE day42_leased_sched)
target_include_directories(leased_sched_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day42_leased_sched PRIVATE /W4 /permissive-)
    target_compile_options(leased_sched_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day42_leased_sched PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(leased_sched_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY42_TEST_CASES
    submit_and_complete_basic
    idempotent_submission_dedup
    priority_and_capability_dispatch
    worker_capacity_limit
    lease_heartbeat_prevents_reclaim
    worker_crash_lease_expiry_reclaims
    zombie_gc_pause_blocked_by_fencing
    retry_with_exponential_backoff
    max_attempts_moves_to_dead_letter
    non_retryable_fails_immediately
    cancel_pending_and_leased
    periodic_job_rearms_idempotently
    coordinator_crash_and_recover
    end_to_end_chaos
)

foreach(case IN LISTS DAY42_TEST_CASES)
    add_test(NAME lsched_${case} COMMAND leased_sched_demo --case ${case})
endforeach()
