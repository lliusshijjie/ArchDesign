cmake_minimum_required(VERSION 3.20)

project(archdesign_day009 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
add_library(mini_wal STATIC
    src/group_commit.cpp
    src/wal_file.cpp
    src/wal_record.cpp
    src/wal_recovery.cpp
)
target_include_directories(mini_wal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(mini_wal_demo
    main.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_group_commit.cpp
    tests/tests_recovery.cpp
)
target_link_libraries(mini_wal_demo PRIVATE mini_wal)
target_link_libraries(mini_wal PUBLIC Threads::Threads)

foreach(target mini_wal mini_wal_demo)
    if (MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

enable_testing()
foreach(scenario IN ITEMS batching short-tail corrupt-record sync-failure)
    add_test(NAME wal_${scenario} COMMAND mini_wal_demo ${scenario})
    set_tests_properties(wal_${scenario} PROPERTIES TIMEOUT 20)
endforeach()
