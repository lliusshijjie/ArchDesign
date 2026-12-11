cmake_minimum_required(VERSION 3.16)
project(step2_tcp_connection_lifecycle LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "lifecycle_lab uses Linux epoll/eventfd and must be built on Linux or WSL2.")
endif()

find_package(Threads REQUIRED)

set(DAY08_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-008-reactor-echo/code")
set(DAY09_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-009-accept-and-io-loops/code")
set(DAY11_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-011-write-buffer-backpressure/code")

add_executable(lifecycle_lab
    main.cpp
    lifecycle_server.cpp
    lifecycle_scenarios.cpp
    "${DAY08_CODE}/channel.cpp"
    "${DAY08_CODE}/epoll_poller.cpp"
    "${DAY08_CODE}/event_loop.cpp"
    "${DAY09_CODE}/io_loop.cpp"
    "${DAY11_CODE}/output_buffer.cpp"
)
target_include_directories(lifecycle_lab PRIVATE "${DAY08_CODE}" "${DAY09_CODE}" "${DAY11_CODE}")
target_link_libraries(lifecycle_lab PRIVATE Threads::Threads)
target_compile_features(lifecycle_lab PRIVATE cxx_std_20)
set_target_properties(lifecycle_lab PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(lifecycle_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME graceful_shutdown_drain COMMAND lifecycle_lab shutdown-drain)
add_test(NAME peer_eof_cleanup_order COMMAND lifecycle_lab eof-order)
add_test(NAME pending_task_keeps_alive COMMAND lifecycle_lab pending-task)
