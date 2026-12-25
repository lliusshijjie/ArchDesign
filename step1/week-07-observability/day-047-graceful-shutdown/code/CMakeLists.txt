cmake_minimum_required(VERSION 3.20)

project(archdesign_day047 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day47_shutdown STATIC
    src/connection_drainer.cpp
    src/shutdown_coordinator.cpp
)
target_include_directories(day47_shutdown PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(shutdown_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_shutdown.cpp
)
target_link_libraries(shutdown_demo PRIVATE day47_shutdown)
target_include_directories(shutdown_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day47_shutdown PRIVATE /W4 /permissive-)
    target_compile_options(shutdown_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day47_shutdown PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(shutdown_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY47_TEST_CASES
    probes_starting_to_running
    sigterm_flips_readiness_keeps_liveness
    prestop_accepts_stale_routed_traffic
    draining_rejects_new_connections
    idle_keepalive_closed_immediately
    active_keepalive_closes_after_response
    fast_exit_when_drained_early
    deadline_cancels_stragglers
    cleanup_hooks_run_lifo
    cleanup_hook_failure_continues
    idempotent_repeated_sigterm
    prestop_zero_skips_directly_to_draining
    metrics_track_drained_and_aborted
    end_to_end
)

foreach(case IN LISTS DAY47_TEST_CASES)
    add_test(NAME shut_${case} COMMAND shutdown_demo --case ${case})
endforeach()
