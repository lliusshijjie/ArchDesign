cmake_minimum_required(VERSION 3.20)

project(archdesign_day024 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# 分配策略、offset store、group coordinator 分别成模块。
add_library(day24_consumer_group STATIC
    src/assignment.cpp
    src/offset_store.cpp
    src/group_coordinator.cpp
)
target_include_directories(day24_consumer_group PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(group_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_group.cpp
)
target_link_libraries(group_demo PRIVATE day24_consumer_group)
target_include_directories(group_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day24_consumer_group PRIVATE /W4 /permissive-)
    target_compile_options(group_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day24_consumer_group PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(group_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY24_TEST_CASES
    range_assignment
    round_robin
    cooperative
    cooperative_revoked
    join
    sync
    rebalance_add
    leave
    commit_fetch
    generation_fence
    unknown_member
    reset_policy
    heartbeat_expire
    validate
)

foreach(case IN LISTS DAY24_TEST_CASES)
    add_test(NAME group_${case} COMMAND group_demo --case ${case})
endforeach()
