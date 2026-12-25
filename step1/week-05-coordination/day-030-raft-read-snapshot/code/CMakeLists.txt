cmake_minimum_required(VERSION 3.20)

project(archdesign_day030 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day30_raft_advanced STATIC
    src/state_machine.cpp
    src/raft_node.cpp
    src/cluster.cpp
)
target_include_directories(day30_raft_advanced PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(raft_advanced_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_raft_advanced.cpp
)
target_link_libraries(raft_advanced_demo PRIVATE day30_raft_advanced)
target_include_directories(raft_advanced_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day30_raft_advanced PRIVATE /W4 /permissive-)
    target_compile_options(raft_advanced_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day30_raft_advanced PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(raft_advanced_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY30_TEST_CASES
    noop_on_election
    kv_apply
    read_index_linearizable
    read_index_rejects_partitioned
    lease_read_fast_path
    lease_read_expires
    snapshot_compact
    install_snapshot_lagging
    install_snapshot_stale_ignored
    learner_replication
    joint_consensus_quorum
    membership_expand_3_to_5
    membership_shrink_leader_stepdown
    end_to_end
)

foreach(case IN LISTS DAY30_TEST_CASES)
    add_test(NAME raft30_${case} COMMAND raft_advanced_demo --case ${case})
endforeach()
