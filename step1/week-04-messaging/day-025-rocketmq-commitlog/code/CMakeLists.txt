cmake_minimum_required(VERSION 3.20)

project(archdesign_day025 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# CommitLog、ConsumeQueue、IndexFile、Broker 编排分别成模块。
add_library(day25_rocketmq_store STATIC
    src/commit_log.cpp
    src/consume_queue.cpp
    src/index_file.cpp
    src/broker.cpp
)
target_include_directories(day25_rocketmq_store PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(rocketmq_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_store.cpp
)
target_link_libraries(rocketmq_demo PRIVATE day25_rocketmq_store)
target_include_directories(rocketmq_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day25_rocketmq_store PRIVATE /W4 /permissive-)
    target_compile_options(rocketmq_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day25_rocketmq_store PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(rocketmq_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY25_TEST_CASES
    commitlog_append
    commitlog_read
    consumequeue_append
    dispatch
    pull
    tag_filter
    index_lookup
    multi_queue
    dispatch_idempotent
    rebuild
    transaction_commit
    transaction_rollback
    delay
    prepared_order
)

foreach(case IN LISTS DAY25_TEST_CASES)
    add_test(NAME rocketmq_${case} COMMAND rocketmq_demo --case ${case})
endforeach()
