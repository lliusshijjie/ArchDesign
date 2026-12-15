cmake_minimum_required(VERSION 3.16)
project(day020_response_filter_chain LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day020_response_filter_chain is configured for Linux / WSL2")
endif()

add_executable(day020_response_filter_chain
    main.cpp
    builtin_filters.cpp
    filter_scenarios.cpp
)

target_compile_features(day020_response_filter_chain PRIVATE cxx_std_20)
set_target_properties(day020_response_filter_chain PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day020_response_filter_chain PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day020_order_header_and_chunked COMMAND day020_response_filter_chain order-chunked)
add_test(NAME day020_order_transform_vs_compress COMMAND day020_response_filter_chain order-compress)
add_test(NAME day020_flush_lastbuf_and_postpone COMMAND day020_response_filter_chain flush-lastbuf)
