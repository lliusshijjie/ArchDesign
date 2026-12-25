cmake_minimum_required(VERSION 3.20)

project(archdesign_day054 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day54_tenant STATIC
    src/fair_queue.cpp
    src/resource_cgroup.cpp
    src/tenant_isolator.cpp
)
target_include_directories(day54_tenant PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(tenant_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_tenant.cpp
)
target_link_libraries(tenant_demo PRIVATE day54_tenant)
target_include_directories(tenant_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day54_tenant PRIVATE /W4 /permissive-)
    target_compile_options(tenant_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day54_tenant PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(tenant_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY54_TEST_CASES
    drr_equal_weights_fairness
    drr_weighted_proportional_share
    drr_variable_packet_cost
    drr_idle_tenant_resets_deficit
    per_tenant_queue_isolation
    cgroup_cpu_quota_throttling
    cgroup_cpu_period_replenish
    cgroup_memory_high_pressure
    cgroup_memory_max_oom_isolation
    isolator_guaranteed_quota_fairness
    isolator_work_conserving_burst_borrow
    isolator_reclaims_burst_on_sibling_arrival
    isolator_bulkhead_concurrency_isolation
    end_to_end
)

foreach(case IN LISTS DAY54_TEST_CASES)
    add_test(NAME mt_${case} COMMAND tenant_demo --case ${case})
endforeach()
