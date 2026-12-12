cmake_minimum_required(VERSION 3.20)

project(archdesign_day027 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# 业务库、broker、outbox publisher、consumer 分别成模块。
add_library(day27_delivery STATIC
    src/store.cpp
    src/broker.cpp
    src/outbox_publisher.cpp
    src/consumer.cpp
)
target_include_directories(day27_delivery PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(delivery_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_delivery.cpp
)
target_link_libraries(delivery_demo PRIVATE day27_delivery)
target_include_directories(delivery_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day27_delivery PRIVATE /W4 /permissive-)
    target_compile_options(delivery_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day27_delivery PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(delivery_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY27_TEST_CASES
    outbox_atomic
    outbox_publish
    outbox_crash_duplicate
    consumer_apply
    consumer_duplicate
    consumer_ack
    transient_retry
    poison_dlq
    crash_after_apply
    ordering
    inbox_window
    metrics
    multi_order
    missing_order_dlq
)

foreach(case IN LISTS DAY27_TEST_CASES)
    add_test(NAME delivery_${case} COMMAND delivery_demo --case ${case})
endforeach()
