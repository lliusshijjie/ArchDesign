cmake_minimum_required(VERSION 3.16)
project(day016_http_phase_engine LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day016_http_phase_engine requires Linux epoll and timerfd (run on Linux or WSL2)")
endif()

add_executable(day016_http_phase_engine
    main.cpp
    async_scheduler.cpp
    phase_engine.cpp
    phase_scenarios.cpp
)

target_compile_features(day016_http_phase_engine PRIVATE cxx_std_20)
set_target_properties(day016_http_phase_engine PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day016_http_phase_engine PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day016_yield_and_resume COMMAND day016_http_phase_engine yield-and-resume)
add_test(NAME day016_satisfy_any_vs_all COMMAND day016_http_phase_engine satisfy-any-vs-all)
add_test(NAME day016_rewrite_jump_and_error_finalize COMMAND day016_http_phase_engine rewrite-jump-and-error-finalize)
