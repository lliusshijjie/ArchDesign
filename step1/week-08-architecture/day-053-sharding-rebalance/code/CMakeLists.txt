cmake_minimum_required(VERSION 3.20)

project(archdesign_day053 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day53_sharding STATIC
    src/consistent_hash.cpp
    src/slot_router.cpp
    src/hotspot.cpp
)
target_include_directories(day53_sharding PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(sharding_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_sharding.cpp
)
target_link_libraries(sharding_demo PRIVATE day53_sharding)
target_include_directories(sharding_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day53_sharding PRIVATE /W4 /permissive-)
    target_compile_options(sharding_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day53_sharding PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(sharding_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY53_TEST_CASES
    modulo_vs_consistent_hash_movement
    virtual_nodes_improve_balance
    consistent_hash_distinct_replicas
    consistent_hash_remove_node_minimal_churn
    hash_tag_colocation
    slot_balanced_assignment_and_rebalance
    slot_online_migration_zero_loss
    slot_migration_redirects_migrated_key
    hotspot_detector_identifies_skew
    hot_key_salting_spreads_load
    hot_key_scatter_gather_sum
    range_shard_lookup_and_split
    range_shard_rebalance_after_split
    end_to_end
)

foreach(case IN LISTS DAY53_TEST_CASES)
    add_test(NAME shard_${case} COMMAND sharding_demo --case ${case})
endforeach()
