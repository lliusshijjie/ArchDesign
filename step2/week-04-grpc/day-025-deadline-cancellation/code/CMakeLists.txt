cmake_minimum_required(VERSION 3.16)
project(day025_deadline_cancellation LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day025_deadline_cancellation is configured for Linux / WSL2")
endif()

find_package(Threads REQUIRED)

add_executable(day025_deadline_cancellation
    main.cpp
    deadline_context.cpp
    deadline_scenarios.cpp
)

target_compile_features(day025_deadline_cancellation PRIVATE cxx_std_20)
set_target_properties(day025_deadline_cancellation PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day025_deadline_cancellation PRIVATE -Wall -Wextra)
target_link_libraries(day025_deadline_cancellation PRIVATE Threads::Threads)

enable_testing()
add_test(NAME day025_timeout_encoding_and_short_circuit COMMAND day025_deadline_cancellation timeout-header)
add_test(NAME day025_multihop_deadline_propagation COMMAND day025_deadline_cancellation deadline-propagation)
add_test(NAME day025_explicit_cancel_and_cleanup COMMAND day025_deadline_cancellation cancel-propagation)
