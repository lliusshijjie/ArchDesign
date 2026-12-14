cmake_minimum_required(VERSION 3.16)
project(day017_request_memory_pool LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day017_request_memory_pool requires Linux/POSIX file descriptors (run on Linux or WSL2)")
endif()

add_executable(day017_request_memory_pool
    main.cpp
    request_pool.cpp
    pool_resources.cpp
    pool_scenarios.cpp
)

target_compile_features(day017_request_memory_pool PRIVATE cxx_std_20)
set_target_properties(day017_request_memory_pool PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day017_request_memory_pool PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day017_small_large_and_current_advance COMMAND day017_request_memory_pool small-large-advance)
add_test(NAME day017_cleanup_lifo_and_fd_release COMMAND day017_request_memory_pool cleanup-lifo-fd)
add_test(NAME day017_early_abort_and_reset_pitfall COMMAND day017_request_memory_pool abort-and-reset)
