cmake_minimum_required(VERSION 3.16)
project(day053_shared_memory_delivery LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day053_shared_memory_delivery is configured for Linux / WSL2")
endif()

add_executable(day053_shared_memory_delivery
    main.cpp
    udp_shm_transports.cpp
    data_sharing_pool.cpp
    transport_scenarios.cpp
)

target_compile_features(day053_shared_memory_delivery PRIVATE cxx_std_20)
set_target_properties(day053_shared_memory_delivery PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day053_shared_memory_delivery PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day053_copy_count_comparison COMMAND day053_shared_memory_delivery copy-compare)
add_test(NAME day053_shm_ring_delivery COMMAND day053_shared_memory_delivery shm-ring)
add_test(NAME day053_data_sharing_zero_copy_address COMMAND day053_shared_memory_delivery zero-copy-addr)
