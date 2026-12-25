cmake_minimum_required(VERSION 3.20)

project(archdesign_day031 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day31_zk_zab STATIC
    src/data_tree.cpp
    src/session_manager.cpp
    src/zab_cluster.cpp
)
target_include_directories(day31_zk_zab PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(zk_zab_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_zab.cpp
)
target_link_libraries(zk_zab_demo PRIVATE day31_zk_zab)
target_include_directories(zk_zab_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day31_zk_zab PRIVATE /W4 /permissive-)
    target_compile_options(zk_zab_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day31_zk_zab PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(zk_zab_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY31_TEST_CASES
    zxid_encoding
    zab_leader_election
    zab_atomic_broadcast
    zab_epoch_fencing
    zab_recovery_trunc_diff
    znode_crud_and_cas
    sequential_nodes
    ephemeral_no_children
    session_heartbeat_and_expire
    watch_data_one_shot
    watch_exists_create_delete
    watch_children_changed
    leader_election_recipe
    end_to_end
)

foreach(case IN LISTS DAY31_TEST_CASES)
    add_test(NAME zab_${case} COMMAND zk_zab_demo --case ${case})
endforeach()
