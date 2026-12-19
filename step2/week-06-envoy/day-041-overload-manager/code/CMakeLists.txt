cmake_minimum_required(VERSION 3.16)
project(day041_overload_manager LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day041_overload_manager is configured for Linux / WSL2")
endif()

add_executable(day041_overload_manager
    main.cpp
    overload_manager.cpp
    data_plane_guard.cpp
    overload_scenarios.cpp
)

target_compile_features(day041_overload_manager PRIVATE cxx_std_20)
set_target_properties(day041_overload_manager PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day041_overload_manager PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day041_graduated_shedding COMMAND day041_overload_manager graduated-shedding)
add_test(NAME day041_hysteresis_recovery COMMAND day041_overload_manager hysteresis-recovery)
add_test(NAME day041_health_bypass_and_metrics COMMAND day041_overload_manager health-bypass)
