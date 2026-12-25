cmake_minimum_required(VERSION 3.20)

project(archdesign_day039 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day39_cron STATIC
    src/cron_expr.cpp
    src/trigger_store.cpp
    src/cron_scheduler.cpp
)
target_include_directories(day39_cron PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(cron_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_cron.cpp
)
target_link_libraries(cron_demo PRIVATE day39_cron)
target_include_directories(cron_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day39_cron PRIVATE /W4 /permissive-)
    target_compile_options(cron_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day39_cron PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(cron_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY39_TEST_CASES
    cron_parse_star_and_step
    cron_parse_range_and_list
    cron_parse_invalid_rejected
    calendar_leap_year_and_month_end
    misfire_fire_all_catchup
    misfire_fire_once_coalesce
    misfire_do_nothing_skip
    starting_deadline_drops_stale
    concurrency_allow
    concurrency_forbid
    concurrency_replace
    distributed_dedup_two_schedulers
    lease_expiry_takeover_and_fencing
    end_to_end
)

foreach(case IN LISTS DAY39_TEST_CASES)
    add_test(NAME cron_${case} COMMAND cron_demo --case ${case})
endforeach()
