cmake_minimum_required(VERSION 3.20)

project(archdesign_day014 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(mini_kv STATIC
    src/mini_kv.cpp
    src/kv_sstable.cpp
    src/wal.cpp
)
target_include_directories(mini_kv PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(mini_kv_demo
    main.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_kv_operations.cpp
    tests/tests_wal_recovery.cpp
)
target_link_libraries(mini_kv_demo PRIVATE mini_kv)

foreach(target mini_kv mini_kv_demo)
    if (MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

enable_testing()
add_test(NAME mini_kv_demo COMMAND mini_kv_demo)
