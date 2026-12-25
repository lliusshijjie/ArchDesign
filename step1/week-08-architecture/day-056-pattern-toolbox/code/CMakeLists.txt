cmake_minimum_required(VERSION 3.20)

project(archdesign_day056 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day56_toolbox STATIC
    src/catalog.cpp
    src/graph.cpp
    src/advisor.cpp
)
target_include_directories(day56_toolbox PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(toolbox_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_toolbox.cpp
)
target_link_libraries(toolbox_demo PRIVATE day56_toolbox)
target_include_directories(toolbox_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day56_toolbox PRIVATE /W4 /permissive-)
    target_compile_options(toolbox_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day56_toolbox PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(toolbox_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY56_TEST_CASES
    catalog_contains_all_48_core_cards
    catalog_unique_ids_and_nonempty_fields
    catalog_search_by_tag_and_category
    catalog_canonical_families_merge
    graph_is_dag_acyclic
    graph_transitive_prerequisites
    graph_topological_adoption_order
    advisor_payment_system_blueprint
    advisor_high_throughput_ingest_blueprint
    advisor_multi_tenant_saas_blueprint
    advisor_flags_retry_without_idempotency_warning
    advisor_flags_consistency_vs_latency_tradeoff
    advisor_deduplicates_family_overlap
    end_to_end
)

foreach(case IN LISTS DAY56_TEST_CASES)
    add_test(NAME tb56_${case} COMMAND toolbox_demo --case ${case})
endforeach()
