cmake_minimum_required(VERSION 3.20)

project(archdesign_day043 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day43_logging STATIC
    src/json_formatter.cpp
    src/log_context.cpp
    src/redactor.cpp
    src/logger.cpp
)
target_include_directories(day43_logging PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(logging_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_logging.cpp
)
target_link_libraries(logging_demo PRIVATE day43_logging)
target_include_directories(logging_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day43_logging PRIVATE /W4 /permissive-)
    target_compile_options(logging_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day43_logging PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(logging_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY43_TEST_CASES
    json_basic_types
    json_escapes_log_injection
    level_filtering
    context_raii_scope_and_override
    context_snapshot_async_propagation
    redactor_sensitive_keys
    redactor_email_and_phone_patterns
    redactor_card_and_truncation
    sampler_burst_and_thereafter
    sampler_window_reset
    sampler_per_key_isolation
    sampler_never_drops_errors
    metrics_accuracy
    end_to_end
)

foreach(case IN LISTS DAY43_TEST_CASES)
    add_test(NAME log43_${case} COMMAND logging_demo --case ${case})
endforeach()
