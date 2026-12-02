cmake_minimum_required(VERSION 3.20)

project(archdesign_day011 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(slotted_page STATIC
    src/slotted_page.cpp
    src/slotted_page_layout.cpp
)
target_include_directories(slotted_page PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(slotted_page_demo
    main.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_page_records.cpp
    tests/tests_page_structure.cpp
)
target_link_libraries(slotted_page_demo PRIVATE slotted_page)

foreach(target slotted_page slotted_page_demo)
    if (MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

enable_testing()
add_test(NAME slotted_page_demo COMMAND slotted_page_demo)
