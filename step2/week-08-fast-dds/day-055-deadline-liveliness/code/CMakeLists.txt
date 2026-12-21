cmake_minimum_required(VERSION 3.16)
project(day055_deadline_liveliness LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day055_deadline_liveliness is configured for Linux / WSL2")
endif()

add_executable(day055_deadline_liveliness
    main.cpp
    deadline_monitor.cpp
    liveliness_monitor.cpp
    status_scenarios.cpp
)

target_compile_features(day055_deadline_liveliness PRIVATE cxx_std_20)
set_target_properties(day055_deadline_liveliness PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day055_deadline_liveliness PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day055_stop_publishing_triggers_deadline_only COMMAND day055_deadline_liveliness stop-publish)
add_test(NAME day055_process_crash_triggers_liveliness COMMAND day055_deadline_liveliness process-crash)
add_test(NAME day055_manual_by_topic_liveliness_and_recovery COMMAND day055_deadline_liveliness manual-by-topic)
