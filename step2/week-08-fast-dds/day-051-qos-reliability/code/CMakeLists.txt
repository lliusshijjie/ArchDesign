cmake_minimum_required(VERSION 3.16)
project(day051_qos_reliability LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day051_qos_reliability is configured for Linux / WSL2")
endif()

add_executable(day051_qos_reliability
    main.cpp
    qos_matcher.cpp
    rtps_channel.cpp
    qos_scenarios.cpp
)

target_compile_features(day051_qos_reliability PRIVATE cxx_std_20)
set_target_properties(day051_qos_reliability PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day051_qos_reliability PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day051_rxo_qos_compatibility COMMAND day051_qos_reliability rxo-compat)
add_test(NAME day051_best_effort_vs_reliable_loss COMMAND day051_qos_reliability loss-compare)
add_test(NAME day051_transient_local_late_joiner COMMAND day051_qos_reliability transient-local)
