cmake_minimum_required(VERSION 3.20)

project(archdesign_day021 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# 缓存、Bloom、DB、单飞、Cache-Aside 门面分别成模块。
add_library(day21_cache STATIC
    src/bloom.cpp
    src/lru_cache.cpp
    src/database.cpp
    src/singleflight.cpp
    src/cache_aside.cpp
)
target_include_directories(day21_cache PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(day21_cache PUBLIC Threads::Threads)

add_executable(cache_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_cache.cpp
)
target_link_libraries(cache_demo PRIVATE day21_cache)
target_include_directories(cache_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day21_cache PRIVATE /W4 /permissive-)
    target_compile_options(cache_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day21_cache PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(cache_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY21_TEST_CASES
    lru_eviction
    lru_ttl
    bloom
    cache_hit_miss
    negative_cache
    penetration_bloom
    singleflight
    stale_serve
    avalanche_jitter
    write_invalidate
    db_failure_stale
    refresh_updates
    stats
    capacity
)

foreach(case IN LISTS DAY21_TEST_CASES)
    add_test(NAME cache_${case} COMMAND cache_demo --case ${case})
endforeach()
