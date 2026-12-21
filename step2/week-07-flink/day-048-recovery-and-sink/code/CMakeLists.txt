cmake_minimum_required(VERSION 3.16)
project(day048_recovery_and_sink LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day048_recovery_and_sink is configured for Linux / WSL2")
endif()

add_executable(day048_recovery_and_sink
    main.cpp
    external_ledger.cpp
    checkpoint_coordinator.cpp
    two_phase_commit_sink.cpp
    recovery_scenarios.cpp
)

target_compile_features(day048_recovery_and_sink PRIVATE cxx_std_20)
set_target_properties(day048_recovery_and_sink PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day048_recovery_and_sink PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day048_at_least_once_vs_state COMMAND day048_recovery_and_sink at-least-once)
add_test(NAME day048_2pc_post_precommit_crash COMMAND day048_recovery_and_sink 2pc-precommit-crash)
add_test(NAME day048_2pc_abort_uncompleted COMMAND day048_recovery_and_sink 2pc-uncompleted-abort)
