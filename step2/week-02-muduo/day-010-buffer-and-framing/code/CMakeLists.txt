cmake_minimum_required(VERSION 3.16)
project(muduo_buffer_and_framing LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "framing_lab uses Linux epoll/readv and must be built on Linux or WSL2.")
endif()

find_package(Threads REQUIRED)

set(DAY08_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-008-reactor-echo/code")

add_executable(framing_lab
    main.cpp
    input_buffer.cpp
    length_header_codec.cpp
    framing_server.cpp
    client.cpp
    scenarios.cpp
    "${DAY08_CODE}/channel.cpp"
    "${DAY08_CODE}/epoll_poller.cpp"
    "${DAY08_CODE}/event_loop.cpp"
)
target_include_directories(framing_lab PRIVATE "${DAY08_CODE}")
target_link_libraries(framing_lab PRIVATE Threads::Threads)
target_compile_features(framing_lab PRIVATE cxx_std_20)
set_target_properties(framing_lab PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(framing_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME buffer_and_framing COMMAND framing_lab)
