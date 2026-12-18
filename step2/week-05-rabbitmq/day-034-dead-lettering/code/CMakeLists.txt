cmake_minimum_required(VERSION 3.16)
project(day034_dead_lettering LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day034_dead_lettering is configured for Linux / WSL2")
endif()

add_executable(day034_dead_lettering
    main.cpp
    dlx_broker.cpp
    dlx_scenarios.cpp
)

target_compile_features(day034_dead_lettering PRIVATE cxx_std_20)
set_target_properties(day034_dead_lettering PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day034_dead_lettering PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day034_delivery_limit_poison_isolation COMMAND day034_dead_lettering delivery-limit-poison-isolation)
add_test(NAME day034_nack_reject_and_ttl_dlx COMMAND day034_dead_lettering nack-reject-and-ttl-dlx)
add_test(NAME day034_x_death_history_and_dlx_loop_guard COMMAND day034_dead_lettering x-death-history-and-dlx-loop-guard)
