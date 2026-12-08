cmake_minimum_required(VERSION 3.16)
project(muduo_accept_and_io_loops LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "accept_lab uses Linux epoll/eventfd and must be built on Linux or WSL2.")
endif()

find_package(Threads REQUIRED)

set(DAY08_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-008-reactor-echo/code")

add_executable(accept_lab
    main.cpp
    recorder.cpp
    io_loop.cpp
    mini_tcp_server.cpp
    lab_server.cpp
    client.cpp
    scenarios.cpp
    "${DAY08_CODE}/channel.cpp"
    "${DAY08_CODE}/epoll_poller.cpp"
    "${DAY08_CODE}/event_loop.cpp"
)
target_include_directories(accept_lab PRIVATE "${DAY08_CODE}")
target_link_libraries(accept_lab PRIVATE Threads::Threads)
target_compile_features(accept_lab PRIVATE cxx_std_20)
set_target_properties(accept_lab PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(accept_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME accept_and_io_loops COMMAND accept_lab)
