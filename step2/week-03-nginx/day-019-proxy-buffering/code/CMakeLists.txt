cmake_minimum_required(VERSION 3.16)
project(day019_proxy_buffering LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day019_proxy_buffering requires Linux epoll and POSIX sockets (run on Linux or WSL2)")
endif()

find_package(Threads REQUIRED)

add_executable(day019_proxy_buffering
    main.cpp
    temp_spill_file.cpp
    pipe_runner.cpp
    event_pipe.cpp
    buffering_scenarios.cpp
)

target_link_libraries(day019_proxy_buffering PRIVATE Threads::Threads)
target_compile_features(day019_proxy_buffering PRIVATE cxx_std_20)
set_target_properties(day019_proxy_buffering PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day019_proxy_buffering PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day019_fast_downstream_in_memory COMMAND day019_proxy_buffering fast-in-memory)
add_test(NAME day019_slow_downstream_temp_spill COMMAND day019_proxy_buffering slow-temp-spill)
add_test(NAME day019_slow_downstream_no_temp_backpressure COMMAND day019_proxy_buffering slow-backpressure-no-temp)
