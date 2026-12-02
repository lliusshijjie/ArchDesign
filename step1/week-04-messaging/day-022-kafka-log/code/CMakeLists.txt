cmake_minimum_required(VERSION 3.20)

project(archdesign_day022 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# 索引、段、日志、零拷贝计数分别成模块。
add_library(day22_kafka_log STATIC
    src/offset_index.cpp
    src/log_segment.cpp
    src/log.cpp
    src/transfer.cpp
)
target_include_directories(day22_kafka_log PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(kafka_log_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_log.cpp
)
target_link_libraries(kafka_log_demo PRIVATE day22_kafka_log)
target_include_directories(kafka_log_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day22_kafka_log PRIVATE /W4 /permissive-)
    target_compile_options(kafka_log_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day22_kafka_log PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(kafka_log_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY22_TEST_CASES
    append_offsets
    segment_roll
    index_sparse
    index_lookup
    read_basic
    read_across_segments
    read_limits
    truncate
    retention
    empty_log
    index_large
    zero_copy
    buffered_copy
    segment_info
)

foreach(case IN LISTS DAY22_TEST_CASES)
    add_test(NAME kafka_${case} COMMAND kafka_log_demo --case ${case})
endforeach()
