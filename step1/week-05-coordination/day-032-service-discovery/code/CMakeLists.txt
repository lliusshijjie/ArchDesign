cmake_minimum_required(VERSION 3.20)

project(archdesign_day032 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day32_discovery STATIC
    src/registry.cpp
    src/outlier_detector.cpp
    src/balancer.cpp
    src/client_router.cpp
)
target_include_directories(day32_discovery PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(discovery_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_discovery.cpp
)
target_link_libraries(discovery_demo PRIVATE day32_discovery)
target_include_directories(discovery_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day32_discovery PRIVATE /W4 /permissive-)
    target_compile_options(discovery_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day32_discovery PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(discovery_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY32_TEST_CASES
    registry_versioned_watch
    control_plane_cache_resilience
    pick_first_sticky_and_failover
    round_robin_distribution
    smooth_weighted_rr
    p2c_avoids_hot_node
    outlier_consecutive_ejection
    outlier_error_rate_ejection
    outlier_max_ejection_cap
    outlier_recovery_and_backoff
    locality_prefers_local_zone
    locality_spillover
    panic_mode_fallback
    end_to_end
)

foreach(case IN LISTS DAY32_TEST_CASES)
    add_test(NAME discovery_${case} COMMAND discovery_demo --case ${case})
endforeach()
