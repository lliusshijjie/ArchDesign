cmake_minimum_required(VERSION 3.20)

project(archdesign_day038 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day38_k8s_sched STATIC
    src/cluster_cache.cpp
    src/plugins.cpp
    src/scheduler.cpp
)
target_include_directories(day38_k8s_sched PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(k8s_sched_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_scheduler.cpp
)
target_link_libraries(k8s_sched_demo PRIVATE day38_k8s_sched)
target_include_directories(k8s_sched_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day38_k8s_sched PRIVATE /W4 /permissive-)
    target_compile_options(k8s_sched_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day38_k8s_sched PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(k8s_sched_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY38_TEST_CASES
    filter_resources_fit
    filter_node_selector
    filter_taint_toleration
    filter_pod_anti_affinity
    score_least_allocated
    score_balanced_allocation
    score_bin_packing_vs_spread
    priority_queue_ordering
    assume_pod_optimistic_cache
    optimistic_bind_conflict_rollback
    preemption_evicts_lowest_priority
    preemption_respects_equal_priority
    unschedulable_wakes_on_cluster_event
    end_to_end
)

foreach(case IN LISTS DAY38_TEST_CASES)
    add_test(NAME k8s_${case} COMMAND k8s_sched_demo --case ${case})
endforeach()
