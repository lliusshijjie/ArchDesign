cmake_minimum_required(VERSION 3.20)

project(archdesign_day012 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(mvcc_store STATIC
    src/mvcc_transactions.cpp
    src/mvcc_versions.cpp
    src/mvcc_purge.cpp
)
target_include_directories(mvcc_store PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(mvcc_demo
    main.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_visibility.cpp
    tests/tests_version_management.cpp
)
target_link_libraries(mvcc_demo PRIVATE mvcc_store)
add_executable(mvcc_exception_safety tests/exception_safety_test.cpp)
target_link_libraries(mvcc_exception_safety PRIVATE mvcc_store)

foreach(target mvcc_store mvcc_demo mvcc_exception_safety)
    if (MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endforeach()

enable_testing()
add_test(NAME mvcc_demo COMMAND mvcc_demo)
add_test(NAME mvcc_exception_safety COMMAND mvcc_exception_safety)
set_tests_properties(mvcc_demo mvcc_exception_safety PROPERTIES TIMEOUT 30)
