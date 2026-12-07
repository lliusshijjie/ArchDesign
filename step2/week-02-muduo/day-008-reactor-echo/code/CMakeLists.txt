cmake_minimum_required(VERSION 3.16)
project(step2_reactor_echo LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "step2_reactor_echo uses Linux epoll and must be built on Linux or WSL2.")
endif()

add_executable(reactor_echo_lab
    main.cpp
    channel.cpp
    epoll_poller.cpp
    event_loop.cpp
    echo_scenarios.cpp
)
target_compile_features(reactor_echo_lab PRIVATE cxx_std_20)
set_target_properties(reactor_echo_lab PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(reactor_echo_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME idle_vs_active COMMAND reactor_echo_lab idle-active)
add_test(NAME level_triggered_unread COMMAND reactor_echo_lab lt-unread)
add_test(NAME tie_guard_and_eof COMMAND reactor_echo_lab tie-eof)
