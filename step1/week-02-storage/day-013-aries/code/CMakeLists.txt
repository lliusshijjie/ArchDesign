cmake_minimum_required(VERSION 3.20)

project(archdesign_day013 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(aries STATIC
    src/aries.cpp
    src/aries_buffer.cpp
    src/aries_log.cpp
    src/aries_recovery.cpp
)
target_include_directories(aries PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(aries_demo
    main.cpp
    demo.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_redo.cpp
    tests/tests_undo.cpp
    tests/tests_checkpoints.cpp
)
target_link_libraries(aries_demo PRIVATE aries)

foreach(target aries aries_demo)
    if (MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

enable_testing()
add_test(NAME aries_demo COMMAND aries_demo)
