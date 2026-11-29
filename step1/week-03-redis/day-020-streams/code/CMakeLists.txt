cmake_minimum_required(VERSION 3.20)

project(archdesign_day020 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ID、Stream 日志、ConsumerGroup/PEL、Broker 门面分别成模块。
add_library(day20_streams STATIC
    src/id.cpp
    src/stream.cpp
    src/group.cpp
    src/broker.cpp
)
target_include_directories(day20_streams PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(streams_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_stream.cpp
    tests/tests_group.cpp
)
target_link_libraries(streams_demo PRIVATE day20_streams)
target_include_directories(streams_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day20_streams PRIVATE /W4 /permissive-)
    target_compile_options(streams_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day20_streams PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(streams_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY20_TEST_CASES
    id
    xadd_read
    xadd_order
    trim
    group_read
    group_start_last
    ack
    pending_summary
    read_pending
    autoclaim
    autoclaim_deleted
    xclaim
    noack
    groups_info
)

foreach(case IN LISTS DAY20_TEST_CASES)
    add_test(NAME stream_${case} COMMAND streams_demo --case ${case})
endforeach()
