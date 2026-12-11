cmake_minimum_required(VERSION 3.16)
project(day015_graceful_reload LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day015_graceful_reload requires Linux epoll, fork, and POSIX sockets (run on Linux or WSL2)")
endif()

add_executable(day015_graceful_reload
    main.cpp
    config_store.cpp
    worker_process.cpp
    master_controller.cpp
    reload_scenarios.cpp
)

target_compile_features(day015_graceful_reload PRIVATE cxx_std_20)
set_target_properties(day015_graceful_reload PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day015_graceful_reload PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day015_graceful_reload_two_generations COMMAND day015_graceful_reload graceful-reload)
add_test(NAME day015_invalid_config_rollback COMMAND day015_graceful_reload invalid-config)
add_test(NAME day015_timeout_and_crash_respawn COMMAND day015_graceful_reload timeout-and-respawn)
