cmake_minimum_required(VERSION 3.20)

project(archdesign_day036 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day36_gmp STATIC
    src/netpoller.cpp
    src/processor.cpp
    src/scheduler.cpp
)
target_include_directories(day36_gmp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(gmp_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_gmp.cpp
)
target_link_libraries(gmp_demo PRIVATE day36_gmp)
target_include_directories(gmp_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day36_gmp PRIVATE /W4 /permissive-)
    target_compile_options(gmp_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day36_gmp PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(gmp_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY36_TEST_CASES
    spawn_and_run_basic
    runnext_lifo_locality
    local_queue_overflow_to_global
    global_queue_fairness_61
    work_stealing_balances_load
    spinning_m_cap
    sysmon_preempts_cpu_hog
    preempted_g_resumes_and_finishes
    syscall_handoffp_keeps_p_busy
    syscall_return_requeues_g
    netpoller_nonblocking_io
    m_count_grows_on_blocking_syscalls
    metrics_track_steals_and_preemptions
    end_to_end
)

foreach(case IN LISTS DAY36_TEST_CASES)
    add_test(NAME gmp_${case} COMMAND gmp_demo --case ${case})
endforeach()
