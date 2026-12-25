cmake_minimum_required(VERSION 3.20)

project(archdesign_day050 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day50_config STATIC
    src/config_server.cpp
    src/config_client.cpp
)
target_include_directories(day50_config PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(config_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_config.cpp
)
target_link_libraries(config_demo PRIVATE day50_config)
target_include_directories(config_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day50_config PRIVATE /W4 /permissive-)
    target_compile_options(config_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day50_config PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(config_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY50_TEST_CASES
    publish_and_namespace_isolation
    rollback_bumps_version_monotonically
    long_poll_immediate_when_behind
    long_poll_wakes_on_publish
    long_poll_timeout_304
    canary_by_instance_allowlist
    canary_by_label_and_percentage
    canary_promote_and_abort
    client_change_listener_diff
    client_rejects_invalid_config_keeps_lkg
    client_outage_retains_memory_cache
    client_bootstrap_from_local_disk_snapshot
    client_ignores_stale_push
    end_to_end
)

foreach(case IN LISTS DAY50_TEST_CASES)
    add_test(NAME cfg50_${case} COMMAND config_demo --case ${case})
endforeach()
