cmake_minimum_required(VERSION 3.20)

project(archdesign_day037 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day37_tokio STATIC
    src/reactor.cpp
    src/runtime.cpp
    src/select_channel.cpp
)
target_include_directories(day37_tokio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(tokio_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_tokio.cpp
)
target_link_libraries(tokio_demo PRIVATE day37_tokio)
target_include_directories(tokio_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day37_tokio PRIVATE /W4 /permissive-)
    target_compile_options(tokio_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day37_tokio PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(tokio_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY37_TEST_CASES
    basic_task_poll_ready
    waker_park_and_wakeup
    timer_driver_ordering
    coop_budget_prevents_starvation
    blocking_pool_isolation
    blocking_pool_bounded_concurrency
    channel_recv_cancel_safe
    select_cancels_loser
    select_timeout_cancels_slow_op
    unsafe_reader_loses_partial_data_on_cancel
    cancel_safe_reader_preserves_buffer
    task_set_structured_cancel
    shutdown_drains_or_cancels
    end_to_end
)

foreach(case IN LISTS DAY37_TEST_CASES)
    add_test(NAME tokio_${case} COMMAND tokio_demo --case ${case})
endforeach()
