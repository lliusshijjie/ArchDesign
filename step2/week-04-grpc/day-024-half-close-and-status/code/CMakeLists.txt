cmake_minimum_required(VERSION 3.16)
project(day024_half_close_and_status LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day024_half_close_and_status is configured for Linux / WSL2")
endif()

add_executable(day024_half_close_and_status
    main.cpp
    half_close_stream.cpp
    half_close_scenarios.cpp
)

target_compile_features(day024_half_close_and_status PRIVATE cxx_std_20)
set_target_properties(day024_half_close_and_status PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day024_half_close_and_status PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day024_client_half_close_drain_responses COMMAND day024_half_close_and_status half-close-drain)
add_test(NAME day024_trailers_only_rejection COMMAND day024_half_close_and_status trailers-only)
add_test(NAME day024_early_server_finish_and_wire_order COMMAND day024_half_close_and_status early-finish)
