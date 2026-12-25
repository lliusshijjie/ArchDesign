cmake_minimum_required(VERSION 3.20)

project(archdesign_day033 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day33_rate_limit STATIC
    src/limiters.cpp
    src/quota_store.cpp
    src/distributed_quota.cpp
)
target_include_directories(day33_rate_limit PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(rate_limit_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_rate_limit.cpp
)
target_link_libraries(rate_limit_demo PRIVATE day33_rate_limit)
target_include_directories(rate_limit_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day33_rate_limit PRIVATE /W4 /permissive-)
    target_compile_options(rate_limit_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day33_rate_limit PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(rate_limit_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY33_TEST_CASES
    fixed_window_boundary_spike
    sliding_window_log_exact
    sliding_window_counter_smooth
    token_bucket_burst_and_refill
    token_bucket_weighted_cost
    leaky_bucket_smoothing
    central_store_atomic_lua
    distributed_batch_amortizes_rpc
    distributed_lease_expiry
    distributed_partial_batch
    fail_open_vs_fail_closed
    tenant_isolation_fairness
    global_cap_enforcement
    end_to_end
)

foreach(case IN LISTS DAY33_TEST_CASES)
    add_test(NAME ratelimit_${case} COMMAND rate_limit_demo --case ${case})
endforeach()
