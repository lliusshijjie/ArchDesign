cmake_minimum_required(VERSION 3.20)

project(archdesign_day041 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)

add_library(day41_conn_pool STATIC
    src/concurrent_bag.cpp
    src/connection_pool.cpp
)
target_include_directories(day41_conn_pool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(day41_conn_pool PUBLIC Threads::Threads)

add_executable(conn_pool_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_pool.cpp
)
target_link_libraries(conn_pool_demo PRIVATE day41_conn_pool)
target_include_directories(conn_pool_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day41_conn_pool PRIVATE /W4 /permissive-)
    target_compile_options(conn_pool_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day41_conn_pool PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(conn_pool_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY41_TEST_CASES
    borrow_and_return_basic
    thread_local_fast_path
    steal_from_other_worker_cache
    proxy_double_close_safe
    proxy_use_after_close_rejected
    max_pool_size_enforced
    direct_handoff_to_waiter
    validation_bypass_window
    broken_connection_evicted_and_replaced
    leak_detection_reports_unreturned
    idle_timeout_preserves_min_idle
    max_lifetime_retires_gracefully
    multithreaded_contention_safety
    end_to_end
)

foreach(case IN LISTS DAY41_TEST_CASES)
    add_test(NAME pool_${case} COMMAND conn_pool_demo --case ${case})
endforeach()
