cmake_minimum_required(VERSION 3.20)

project(archdesign_day029 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Raft 节点、确定性集群分别成模块。
add_library(day29_raft STATIC
    src/raft_node.cpp
    src/cluster.cpp
)
target_include_directories(day29_raft PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(raft_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_raft.cpp
)
target_link_libraries(raft_demo PRIVATE day29_raft)
target_include_directories(raft_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day29_raft PRIVATE /W4 /permissive-)
    target_compile_options(raft_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day29_raft PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(raft_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY29_TEST_CASES
    initial_follower
    single_node_leader
    majority_election
    vote_rejects_stale
    log_up_to_date
    heartbeat
    replicate
    commit
    log_conflict
    term_fencing
    partition_minority
    partition_majority
    catch_up
    end_to_end
)

foreach(case IN LISTS DAY29_TEST_CASES)
    add_test(NAME raft_${case} COMMAND raft_demo --case ${case})
endforeach()
