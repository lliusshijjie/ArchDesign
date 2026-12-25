cmake_minimum_required(VERSION 3.20)

project(archdesign_day055 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)

add_library(day55_toolkit STATIC
    src/executor.cpp
    src/timer_service.cpp
    src/config_store.cpp
    src/observability.cpp
    src/toolkit.cpp
)
target_include_directories(day55_toolkit PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(day55_toolkit PUBLIC Threads::Threads)

add_executable(toolkit_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_toolkit.cpp
)
target_link_libraries(toolkit_demo PRIVATE day55_toolkit)
target_include_directories(toolkit_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day55_toolkit PRIVATE /W4 /permissive-)
    target_compile_options(toolkit_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day55_toolkit PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(toolkit_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY55_TEST_CASES
    executor_runs_concurrent_tasks
    executor_bounded_queue_reject
    executor_caller_runs_backpressure
    executor_graceful_drain_shutdown
    timer_one_shot_and_ordering
    timer_cancel_prevents_execution
    timer_periodic_and_cancel
    config_typed_get_and_watch
    config_validation_rejects_bad_update
    observability_json_log_and_metrics
    app_submit_records_red_metrics
    app_hot_reloads_log_level
    app_shutdown_drains_and_runs_lifo_hooks
    end_to_end
)

foreach(case IN LISTS DAY55_TEST_CASES)
    add_test(NAME infra_${case} COMMAND toolkit_demo --case ${case})
endforeach()
