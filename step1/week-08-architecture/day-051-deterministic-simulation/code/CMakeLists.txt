cmake_minimum_required(VERSION 3.20)

project(archdesign_day051 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day51_sim STATIC
    src/sim_engine.cpp
    src/failpoint.cpp
    src/checker.cpp
    src/replicated_register.cpp
)
target_include_directories(day51_sim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(sim_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_sim.cpp
)
target_link_libraries(sim_demo PRIVATE day51_sim)
target_include_directories(sim_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day51_sim PRIVATE /W4 /permissive-)
    target_compile_options(sim_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day51_sim PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(sim_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY51_TEST_CASES
    sim_deterministic_replay_identical
    sim_different_seeds_explore_paths
    sim_network_drop_and_dup
    sim_network_reordering
    sim_network_asymmetric_partition
    failpoint_once_and_every_n
    failpoint_crash_and_error
    checker_sequential_linearizable
    checker_concurrent_overlap_linearizable
    checker_detects_stale_read_violation
    checker_detects_value_inversion
    seed_sweep_finds_buggy_replicator
    failing_seed_reproduces_deterministically
    fixed_replicator_passes_all_seeds
)

foreach(case IN LISTS DAY51_TEST_CASES)
    add_test(NAME ${case} COMMAND sim_demo --case ${case})
endforeach()
