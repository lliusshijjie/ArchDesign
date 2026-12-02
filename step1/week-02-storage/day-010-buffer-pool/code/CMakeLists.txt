cmake_minimum_required(VERSION 3.20)

project(archdesign_day010 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(buffer_pool STATIC
    src/buffer_pool.cpp
    src/buffer_pool_lru.cpp
    src/page_store.cpp
)
target_include_directories(buffer_pool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(buffer_pool_demo
    main.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_buffer_pool.cpp
    tests/tests_lru.cpp
)
target_link_libraries(buffer_pool_demo PRIVATE buffer_pool)

foreach(target buffer_pool buffer_pool_demo)
    if (MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

enable_testing()
add_test(NAME buffer_pool_demo COMMAND buffer_pool_demo)
