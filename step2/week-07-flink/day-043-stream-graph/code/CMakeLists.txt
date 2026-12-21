cmake_minimum_required(VERSION 3.16)
project(day043_stream_graph LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day043_stream_graph is configured for Linux / WSL2")
endif()

add_executable(day043_stream_graph
    main.cpp
    stream_graph.cpp
    key_group_partitioner.cpp
    pipeline_executor.cpp
    graph_scenarios.cpp
)

target_compile_features(day043_stream_graph PRIVATE cxx_std_20)
set_target_properties(day043_stream_graph PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day043_stream_graph PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day043_operator_chaining COMMAND day043_stream_graph chaining)
add_test(NAME day043_key_group_routing COMMAND day043_stream_graph key-routing)
add_test(NAME day043_rescale_and_rebalance COMMAND day043_stream_graph rescale-rebalance)
