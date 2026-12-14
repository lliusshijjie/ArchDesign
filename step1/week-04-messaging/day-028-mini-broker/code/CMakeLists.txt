cmake_minimum_required(VERSION 3.20)

project(archdesign_day028 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# stem、partition log、broker 分别成模块。
add_library(day28_mini_broker STATIC
    src/segment.cpp
    src/partition_log.cpp
    src/broker.cpp
)
target_include_directories(day28_mini_broker PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(mini_broker_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_broker.cpp
)
target_link_libraries(mini_broker_demo PRIVATE day28_mini_broker)
target_include_directories(mini_broker_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day28_mini_broker PRIVATE /W4 /permissive-)
    target_compile_options(mini_broker_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day28_mini_broker PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(mini_broker_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY28_TEST_CASES
    partition_for
    produce_offsets
    segment_roll
    segment_index
    log_read
    fetch_ack
    redeliver_unacked
    multiple_groups
    retention
    offset_out_of_range
    truncate
    rebuild
    multi_topic
    end_to_end
)

foreach(case IN LISTS DAY28_TEST_CASES)
    add_test(NAME mini_broker_${case} COMMAND mini_broker_demo --case ${case})
endforeach()
