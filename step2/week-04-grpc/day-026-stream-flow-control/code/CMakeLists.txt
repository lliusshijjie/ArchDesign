cmake_minimum_required(VERSION 3.16)
project(day026_stream_flow_control LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day026_stream_flow_control is configured for Linux / WSL2")
endif()

add_executable(day026_stream_flow_control
    main.cpp
    flow_control.cpp
    flow_scenarios.cpp
)

target_compile_features(day026_stream_flow_control PRIVATE cxx_std_20)
set_target_properties(day026_stream_flow_control PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day026_stream_flow_control PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day026_fast_vs_slow_reader_backpressure COMMAND day026_stream_flow_control fast-vs-slow)
add_test(NAME day026_multiplexed_isolation_vs_conn_starvation COMMAND day026_stream_flow_control multiplex-window)
add_test(NAME day026_window_update_threshold_and_errors COMMAND day026_stream_flow_control window-errors)
