cmake_minimum_required(VERSION 3.16)
project(day018_upstream_proxy LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day018_upstream_proxy requires Linux epoll, eventfd, and POSIX sockets (run on Linux or WSL2)")
endif()

find_package(Threads REQUIRED)

add_executable(day018_upstream_proxy
    main.cpp
    mock_upstreams.cpp
    upstream_proxy.cpp
    proxy_scenarios.cpp
)

target_link_libraries(day018_upstream_proxy PRIVATE Threads::Threads)
target_compile_features(day018_upstream_proxy PRIVATE cxx_std_20)
set_target_properties(day018_upstream_proxy PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day018_upstream_proxy PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day018_connect_refused_and_failover COMMAND day018_upstream_proxy connect-refused)
add_test(NAME day018_header_read_timeout_504 COMMAND day018_upstream_proxy header-timeout)
add_test(NAME day018_mid_body_timeout_post_header COMMAND day018_upstream_proxy body-timeout)
