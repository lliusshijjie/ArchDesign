cmake_minimum_required(VERSION 3.16)
project(day032_prefetch_and_backpressure LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day032_prefetch_and_backpressure is configured for Linux / WSL2")
endif()

add_executable(day032_prefetch_and_backpressure
    main.cpp
    prefetch_broker.cpp
    prefetch_scenarios.cpp
)

target_compile_features(day032_prefetch_and_backpressure PRIVATE cxx_std_20)
set_target_properties(day032_prefetch_and_backpressure PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day032_prefetch_and_backpressure PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day032_prefetch_0_vs_1_vs_n COMMAND day032_prefetch_and_backpressure prefetch-0-vs-1-vs-n)
add_test(NAME day032_slow_vs_fast_dispatch COMMAND day032_prefetch_and_backpressure slow-vs-fast-dispatch)
add_test(NAME day032_per_consumer_vs_channel_global COMMAND day032_prefetch_and_backpressure per-consumer-vs-channel-global)
