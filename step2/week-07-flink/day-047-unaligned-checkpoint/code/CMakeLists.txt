cmake_minimum_required(VERSION 3.16)
project(day047_unaligned_checkpoint LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day047_unaligned_checkpoint is configured for Linux / WSL2")
endif()

add_executable(day047_unaligned_checkpoint
    main.cpp
    backpressure_channel.cpp
    unaligned_barrier_handler.cpp
    unaligned_scenarios.cpp
)

target_compile_features(day047_unaligned_checkpoint PRIVATE cxx_std_20)
set_target_properties(day047_unaligned_checkpoint PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day047_unaligned_checkpoint PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day047_aligned_vs_unaligned_tradeoff COMMAND day047_unaligned_checkpoint aligned-vs-unaligned)
add_test(NAME day047_inflight_channel_recovery COMMAND day047_unaligned_checkpoint inflight-recovery)
add_test(NAME day047_aligned_timeout_fallback COMMAND day047_unaligned_checkpoint timeout-fallback)
