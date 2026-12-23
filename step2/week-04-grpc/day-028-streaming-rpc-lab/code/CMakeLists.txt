cmake_minimum_required(VERSION 3.16)
project(day028_streaming_rpc_lab LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day028_streaming_rpc_lab is configured for Linux / WSL2")
endif()

find_package(Threads REQUIRED)

add_executable(day028_streaming_rpc_lab
    main.cpp
    lab_framing.cpp
    budgeted_rpc_engine.cpp
    review_scenarios.cpp
)

target_compile_features(day028_streaming_rpc_lab PRIVATE cxx_std_20)
set_target_properties(day028_streaming_rpc_lab PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day028_streaming_rpc_lab PRIVATE -Wall -Wextra)
target_link_libraries(day028_streaming_rpc_lab PRIVATE Threads::Threads)

enable_testing()
add_test(NAME day028_framed_half_close_healthy_flow COMMAND day028_streaming_rpc_lab half-close-healthy)
add_test(NAME day028_slow_reader_isolation_and_flow_control COMMAND day028_streaming_rpc_lab slow-reader-isolation)
add_test(NAME day028_deadline_and_cancel_under_backpressure COMMAND day028_streaming_rpc_lab deadline-and-cancel)
add_test(NAME day028_retry_commit_boundary_integration COMMAND day028_streaming_rpc_lab retry-commit)
add_test(NAME day028_cancel_window_recovery COMMAND day028_streaming_rpc_lab cancel-window)
