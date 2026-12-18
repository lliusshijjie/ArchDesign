cmake_minimum_required(VERSION 3.16)
project(day033_quorum_queue LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day033_quorum_queue is configured for Linux / WSL2")
endif()

add_executable(day033_quorum_queue
    main.cpp
    quorum_cluster.cpp
    quorum_scenarios.cpp
)

target_compile_features(day033_quorum_queue PRIVATE cxx_std_20)
set_target_properties(day033_quorum_queue PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day033_quorum_queue PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day033_quorum_replicate_and_confirm COMMAND day033_quorum_queue quorum-replicate-and-confirm)
add_test(NAME day033_leader_failover_no_loss COMMAND day033_quorum_queue leader-failover-no-loss)
add_test(NAME day033_minority_blocks_writes COMMAND day033_quorum_queue minority-blocks-writes)
