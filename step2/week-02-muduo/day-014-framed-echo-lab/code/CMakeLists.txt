cmake_minimum_required(VERSION 3.16)
project(step2_framed_echo_lab LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "framed_echo_lab uses Linux epoll/eventfd/readv and must be built on Linux or WSL2.")
endif()

find_package(Threads REQUIRED)

set(DAY08_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-008-reactor-echo/code")
set(DAY09_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-009-accept-and-io-loops/code")
set(DAY10_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-010-buffer-and-framing/code")
set(DAY11_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-011-write-buffer-backpressure/code")

add_executable(framed_echo_lab
    main.cpp
    framed_echo_server.cpp
    framed_echo_conn.cpp
    review_scenarios.cpp
    scenarios/scenario_support.cpp
    scenarios/framing.cpp
    scenarios/slow_isolation.cpp
    scenarios/disconnect_cleanup.cpp
    "${DAY08_CODE}/channel.cpp"
    "${DAY08_CODE}/epoll_poller.cpp"
    "${DAY08_CODE}/event_loop.cpp"
    "${DAY09_CODE}/io_loop.cpp"
    "${DAY10_CODE}/input_buffer.cpp"
    "${DAY10_CODE}/length_header_codec.cpp"
    "${DAY11_CODE}/output_buffer.cpp"
)
target_include_directories(framed_echo_lab PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${DAY08_CODE}" "${DAY09_CODE}" "${DAY10_CODE}" "${DAY11_CODE}")
target_link_libraries(framed_echo_lab PRIVATE Threads::Threads)
target_compile_features(framed_echo_lab PRIVATE cxx_std_20)
set_target_properties(framed_echo_lab PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(framed_echo_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME framed_echo_correctness COMMAND framed_echo_lab framing)
add_test(NAME slow_reader_isolation_and_cap COMMAND framed_echo_lab slow-isolation)
add_test(NAME disconnect_while_draining_cleanup COMMAND framed_echo_lab disconnect-cleanup)
