cmake_minimum_required(VERSION 3.16)
project(day045_keyed_state_timers LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day045_keyed_state_timers is configured for Linux / WSL2")
endif()

add_executable(day045_keyed_state_timers
    main.cpp
    keyed_state_backend.cpp
    timer_service.cpp
    session_process_function.cpp
    state_scenarios.cpp
)

target_compile_features(day045_keyed_state_timers PRIVATE cxx_std_20)
set_target_properties(day045_keyed_state_timers PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day045_keyed_state_timers PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day045_keyed_state_isolation COMMAND day045_keyed_state_timers key-isolation)
add_test(NAME day045_timer_dedup_and_cancel COMMAND day045_keyed_state_timers timer-dedup)
add_test(NAME day045_snapshot_and_proc_timer COMMAND day045_keyed_state_timers snapshot-proc-timer)
