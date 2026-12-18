cmake_minimum_required(VERSION 3.16)
project(day035_reliable_delivery_lab LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day035_reliable_delivery_lab is configured for Linux / WSL2")
endif()

add_executable(day035_reliable_delivery_lab
    main.cpp
    reliable_pipeline.cpp
    lab_scenarios.cpp
)

target_compile_features(day035_reliable_delivery_lab PRIVATE cxx_std_20)
set_target_properties(day035_reliable_delivery_lab PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day035_reliable_delivery_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day035_healthy_e2e_pipeline COMMAND day035_reliable_delivery_lab healthy-e2e-pipeline)
add_test(NAME day035_publisher_disconnect_indoubt_idempotent COMMAND day035_reliable_delivery_lab publisher-disconnect-indoubt-idempotent)
add_test(NAME day035_consumer_crash_and_leader_failover COMMAND day035_reliable_delivery_lab consumer-crash-and-leader-failover)
add_test(NAME day035_poison_dlq_and_slow_consumer_isolation COMMAND day035_reliable_delivery_lab poison-dlq-and-slow-consumer-isolation)
