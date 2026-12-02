cmake_minimum_required(VERSION 3.20)

project(archdesign_day008 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(mini_lsm STATIC
    src/mini_lsm.cpp
    src/lsm_wal.cpp
    src/lsm_sstable.cpp
)
target_include_directories(mini_lsm PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(mini_lsm_demo
    main.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_operations.cpp
    tests/tests_persistence.cpp
)
target_link_libraries(mini_lsm_demo PRIVATE mini_lsm)

foreach(target mini_lsm mini_lsm_demo)
    if (MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

enable_testing()
add_test(NAME mini_lsm_demo COMMAND mini_lsm_demo)
