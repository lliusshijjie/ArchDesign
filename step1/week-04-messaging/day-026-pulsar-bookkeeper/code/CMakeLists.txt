cmake_minimum_required(VERSION 3.20)

project(archdesign_day026 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Bookie、BookKeeper ledger、ManagedLedger、tiered storage、broker 分别成模块。
add_library(day26_pulsar_store STATIC
    src/bookie.cpp
    src/ledger.cpp
    src/tiered_storage.cpp
    src/managed_ledger.cpp
    src/broker.cpp
)
target_include_directories(day26_pulsar_store PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(pulsar_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_pulsar.cpp
)
target_link_libraries(pulsar_demo PRIVATE day26_pulsar_store)
target_include_directories(pulsar_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day26_pulsar_store PRIVATE /W4 /permissive-)
    target_compile_options(pulsar_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day26_pulsar_store PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(pulsar_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY26_TEST_CASES
    bookie
    ledger_quorum
    ledger_failure
    ledger_failover
    managed_roll
    position_read
    publish_receive
    ack
    redeliver
    independent_cursors
    tiered_offload
    tiered_read
    read_from
    multi_topic
)

foreach(case IN LISTS DAY26_TEST_CASES)
    add_test(NAME pulsar_${case} COMMAND pulsar_demo --case ${case})
endforeach()
