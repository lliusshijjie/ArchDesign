cmake_minimum_required(VERSION 3.20)

project(archdesign_day048 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day48_plugins STATIC
    src/spi_registry.cpp
    src/filter_chain.cpp
    src/builtin_filters.cpp
)
target_include_directories(day48_plugins PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(plugins_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_plugins.cpp
)
target_link_libraries(plugins_demo PRIVATE day48_plugins)
target_include_directories(plugins_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day48_plugins PRIVATE /W4 /permissive-)
    target_compile_options(plugins_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day48_plugins PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(plugins_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY48_TEST_CASES
    spi_register_and_instantiate
    spi_version_compatibility
    spi_duplicate_name_rejected
    onion_execution_order
    short_circuit_skips_downstream_and_backend
    cache_filter_hit_and_miss
    priority_sorting_overrides_registration_order
    capability_sandbox_blocks_unauthorized_mutation
    fuel_budget_traps_runaway_plugin
    fault_isolation_fail_open
    fault_isolation_fail_closed
    plugin_hot_disable_and_swap
    grpc_interceptor_metadata_propagation
    end_to_end
)

foreach(case IN LISTS DAY48_TEST_CASES)
    add_test(NAME plug_${case} COMMAND plugins_demo --case ${case})
endforeach()
