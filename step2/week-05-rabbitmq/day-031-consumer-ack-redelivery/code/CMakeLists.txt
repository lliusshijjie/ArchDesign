cmake_minimum_required(VERSION 3.16)
project(day031_consumer_ack_redelivery LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day031_consumer_ack_redelivery is configured for Linux / WSL2")
endif()

add_executable(day031_consumer_ack_redelivery
    main.cpp
    ack_broker.cpp
    ack_scenarios.cpp
)

target_compile_features(day031_consumer_ack_redelivery PRIVATE cxx_std_20)
set_target_properties(day031_consumer_ack_redelivery PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day031_consumer_ack_redelivery PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day031_auto_vs_manual_ack COMMAND day031_consumer_ack_redelivery auto-vs-manual-ack)
add_test(NAME day031_crash_after_write_before_ack COMMAND day031_consumer_ack_redelivery crash-after-write-before-ack)
add_test(NAME day031_nack_requeue_vs_discard COMMAND day031_consumer_ack_redelivery nack-requeue-vs-discard)
