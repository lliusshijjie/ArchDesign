cmake_minimum_required(VERSION 3.20)
project(step2_payload_filtering LANGUAGES CXX)

set(DAY02_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-002-hnsw-graph-search/code")
add_executable(payload_filter_lab main.cpp filter_lab.cpp payload_index.cpp "${DAY02_CODE}/graph_search.cpp")
target_include_directories(payload_filter_lab PRIVATE "${DAY02_CODE}")
target_compile_features(payload_filter_lab PRIVATE cxx_std_20)
set_target_properties(payload_filter_lab PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME cardinality_routing COMMAND payload_filter_lab routing)
add_test(NAME post_filter_truncation COMMAND payload_filter_lab post-filter)
add_test(NAME filtered_graph_connectivity COMMAND payload_filter_lab connectivity)
