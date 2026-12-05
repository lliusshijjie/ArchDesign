cmake_minimum_required(VERSION 3.20)

project(archdesign_day023 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# batch、accumulator、broker、producer 分别成模块。
add_library(day23_producer STATIC
    src/batch.cpp
    src/accumulator.cpp
    src/broker.cpp
    src/producer.cpp
)
target_include_directories(day23_producer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(producer_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_producer.cpp
)
target_link_libraries(producer_demo PRIVATE day23_producer)
target_include_directories(producer_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day23_producer PRIVATE /W4 /permissive-)
    target_compile_options(producer_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day23_producer PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(producer_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY23_TEST_CASES
    batch_accumulate
    linger
    flush
    partitions
    acks
    retry_success
    retry_exhausted
    idempotent_duplicate
    non_idempotent_duplicate
    out_of_order
    buffer_full
    batch_full_ready
    order_preserved
    partition_for
)

foreach(case IN LISTS DAY23_TEST_CASES)
    add_test(NAME producer_${case} COMMAND producer_demo --case ${case})
endforeach()
