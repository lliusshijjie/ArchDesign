cmake_minimum_required(VERSION 3.16)
project(step2_eventfd_and_timers LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "step2_eventfd_and_timers uses Linux eventfd/timerfd/epoll and must be built on Linux or WSL2.")
endif()

find_package(Threads REQUIRED)

set(DAY08_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-008-reactor-echo/code")

add_executable(eventfd_timers_lab
    main.cpp
    async_loop.cpp
    timer_queue.cpp
    timer_scenarios.cpp
    "${DAY08_CODE}/channel.cpp"
    "${DAY08_CODE}/epoll_poller.cpp"
    "${DAY08_CODE}/event_loop.cpp"
)
target_include_directories(eventfd_timers_lab PRIVATE "${DAY08_CODE}")
target_link_libraries(eventfd_timers_lab PRIVATE Threads::Threads)
target_compile_features(eventfd_timers_lab PRIVATE cxx_std_20)
set_target_properties(eventfd_timers_lab PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(eventfd_timers_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME same_vs_cross_thread COMMAND eventfd_timers_lab wakeup-order)
add_test(NAME blocking_callback_timer_delay COMMAND eventfd_timers_lab blocking-delay)
add_test(NAME timer_repeat_and_self_cancel COMMAND eventfd_timers_lab repeat-cancel)
