cmake_minimum_required(VERSION 3.16)
project(day056_realtime_data_lab LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day056_realtime_data_lab is configured for Linux / WSL2")
endif()

add_executable(day056_realtime_data_lab
    main.cpp
    realtime_discovery.cpp
    shared_data_pool.cpp
    health_watchdog.cpp
    realtime_channel.cpp
    review_scenarios.cpp
)

target_compile_features(day056_realtime_data_lab PRIVATE cxx_std_20)
set_target_properties(day056_realtime_data_lab PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day056_realtime_data_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day056_discovery_and_zero_copy_flow COMMAND day056_realtime_data_lab zero-copy-flow)
add_test(NAME day056_qos_mismatch_isolation COMMAND day056_realtime_data_lab qos-isolation)
add_test(NAME day056_slow_reader_loan_backpressure COMMAND day056_realtime_data_lab slow-reader-backpressure)
add_test(NAME day056_publisher_crash_deadline_liveliness COMMAND day056_realtime_data_lab publisher-crash)
