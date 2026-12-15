cmake_minimum_required(VERSION 3.16)
project(day021_proxy_lifecycle_lab LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day021_proxy_lifecycle_lab requires Linux epoll, fork, and POSIX sockets (run on Linux or WSL2)")
endif()

find_package(Threads REQUIRED)

add_executable(day021_proxy_lifecycle_lab
    main.cpp
    proxy_config.cpp
    review_upstream.cpp
    spill_file.cpp
    proxy_session.cpp
    proxy_worker.cpp
    proxy_master.cpp
    review_scenarios.cpp
)

target_link_libraries(day021_proxy_lifecycle_lab PRIVATE Threads::Threads)
target_compile_features(day021_proxy_lifecycle_lab PRIVATE cxx_std_20)
set_target_properties(day021_proxy_lifecycle_lab PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day021_proxy_lifecycle_lab PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day021_reload_under_slow_client COMMAND day021_proxy_lifecycle_lab reload-slow-client)
add_test(NAME day021_invalid_config_and_bad_upstream COMMAND day021_proxy_lifecycle_lab invalid-and-bad-upstream)
add_test(NAME day021_slow_client_shutdown_timeout COMMAND day021_proxy_lifecycle_lab shutdown-timeout)
