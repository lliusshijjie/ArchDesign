cmake_minimum_required(VERSION 3.16)
project(day030_publisher_confirms LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day030_publisher_confirms is configured for Linux / WSL2")
endif()

add_executable(day030_publisher_confirms
    main.cpp
    confirm_channel.cpp
    confirm_scenarios.cpp
)

target_compile_features(day030_publisher_confirms PRIVATE cxx_std_20)
set_target_properties(day030_publisher_confirms PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day030_publisher_confirms PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day030_confirm_ordering COMMAND day030_publisher_confirms confirm-ordering)
add_test(NAME day030_mandatory_return_before_ack COMMAND day030_publisher_confirms mandatory-return-before-ack)
add_test(NAME day030_disconnect_indoubt_resend COMMAND day030_publisher_confirms disconnect-indoubt-resend)
