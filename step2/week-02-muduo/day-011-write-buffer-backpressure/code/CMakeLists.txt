cmake_minimum_required(VERSION 3.16)
project(step2_write_buffer_backpressure LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "step2_write_buffer_backpressure uses Linux epoll and must be built on Linux or WSL2.")
endif()

find_package(Threads REQUIRED)

set(DAY08_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-008-reactor-echo/code")

add_executable(write_backpressure_lab
    main.cpp
    output_buffer.cpp
    buffered_connection.cpp
    backpressure_scenarios.cpp
    "${DAY08_CODE}/channel.cpp"
    "${DAY08_CODE}/epoll_poller.cpp"
    "${DAY08_CODE}/event_loop.cpp"
)
target_include_directories(write_backpressure_lab PRIVATE "${DAY08_CODE}")
target_link_libraries(write_backpressure_lab PRIVATE Threads::Threads)
target_compile_features(write_backpressure_lab PRIVATE cxx_std_20)
set_target_properties(write_backpressure_lab PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(write_backpressure_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME normal_vs_slow_reader COMMAND write_backpressure_lab normal-vs-slow)
add_test(NAME high_water_backpressure COMMAND write_backpressure_lab backpressure-cap)
add_test(NAME order_and_fault_error COMMAND write_backpressure_lab order-and-epipe)
