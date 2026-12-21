cmake_minimum_required(VERSION 3.16)
project(day050_dds_discovery LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day050_dds_discovery is configured for Linux / WSL2")
endif()

add_executable(day050_dds_discovery
    main.cpp
    discovery_bus.cpp
    domain_participant.cpp
    discovery_scenarios.cpp
)

target_compile_features(day050_dds_discovery PRIVATE cxx_std_20)
set_target_properties(day050_dds_discovery PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day050_dds_discovery PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day050_writer_first_vs_reader_first COMMAND day050_dds_discovery start-order)
add_test(NAME day050_match_conditions_matrix COMMAND day050_dds_discovery match-matrix)
add_test(NAME day050_participant_leave_unmatch COMMAND day050_dds_discovery leave-unmatch)
