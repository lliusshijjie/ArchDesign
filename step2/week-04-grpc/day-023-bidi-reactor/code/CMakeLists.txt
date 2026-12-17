cmake_minimum_required(VERSION 3.16)
project(day023_bidi_reactor LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day023_bidi_reactor requires Linux threads/POSIX environment (run on Linux or WSL2)")
endif()

find_package(Threads REQUIRED)

add_executable(day023_bidi_reactor
    main.cpp
    callback_executor.cpp
    ownership_tracker.cpp
    bidi_runtime.cpp
    test_reactors.cpp
    bidi_scenarios.cpp
)

target_compile_features(day023_bidi_reactor PRIVATE cxx_std_20)
set_target_properties(day023_bidi_reactor PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day023_bidi_reactor PRIVATE -Wall -Wextra)
target_link_libraries(day023_bidi_reactor PRIVATE Threads::Threads)

enable_testing()
add_test(NAME day023_bidi_ownership_trace COMMAND day023_bidi_reactor ownership-trace)
add_test(NAME day023_client_hold_and_async_producer COMMAND day023_bidi_reactor client-hold)
add_test(NAME day023_violation_guard_and_safe_teardown COMMAND day023_bidi_reactor violation-guard)
