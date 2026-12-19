cmake_minimum_required(VERSION 3.16)
project(day037_xds_ack_nack LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day037_xds_ack_nack is configured for Linux / WSL2")
endif()

add_executable(day037_xds_ack_nack
    main.cpp
    xds_control_plane.cpp
    xds_client.cpp
    xds_scenarios.cpp
)

target_compile_features(day037_xds_ack_nack PRIVATE cxx_std_20)
set_target_properties(day037_xds_ack_nack PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day037_xds_ack_nack PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day037_ack_then_nack_preserves_lkg COMMAND day037_xds_ack_nack ack-nack-lkg)
add_test(NAME day037_stale_nonce_ignored COMMAND day037_xds_ack_nack stale-nonce)
add_test(NAME day037_recovery_after_bad_version COMMAND day037_xds_ack_nack recover-after-nack)
