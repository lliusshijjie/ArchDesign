cmake_minimum_required(VERSION 3.16)
project(day049_stateful_window_lab LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day049_stateful_window_lab is configured for Linux / WSL2")
endif()

add_executable(day049_stateful_window_lab
    main.cpp
    partitioned_source.cpp
    window_state_task.cpp
    transactional_sink_store.cpp
    mini_flink_job.cpp
    review_scenarios.cpp
)

target_compile_features(day049_stateful_window_lab PRIVATE cxx_std_20)
set_target_properties(day049_stateful_window_lab PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day049_stateful_window_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day049_out_of_order_window_baseline COMMAND day049_stateful_window_lab out-of-order)
add_test(NAME day049_crash_and_recover_e2e COMMAND day049_stateful_window_lab crash-recover)
add_test(NAME day049_slow_input_unaligned_cp COMMAND day049_stateful_window_lab slow-unaligned)
add_test(NAME day049_post_precommit_crash_recovery COMMAND day049_stateful_window_lab precommit-crash)
