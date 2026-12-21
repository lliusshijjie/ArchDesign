cmake_minimum_required(VERSION 3.16)
project(day046_checkpoint_barriers LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day046_checkpoint_barriers is configured for Linux / WSL2")
endif()

add_executable(day046_checkpoint_barriers
    main.cpp
    aligned_barrier_handler.cpp
    stateful_task.cpp
    barrier_scenarios.cpp
)

target_compile_features(day046_checkpoint_barriers PRIVATE cxx_std_20)
set_target_properties(day046_checkpoint_barriers PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day046_checkpoint_barriers PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day046_skewed_barrier_alignment COMMAND day046_checkpoint_barriers skewed-alignment)
add_test(NAME day046_multi_channel_broadcast COMMAND day046_checkpoint_barriers multi-channel-broadcast)
add_test(NAME day046_newer_checkpoint_supersedes COMMAND day046_checkpoint_barriers newer-supersedes)
