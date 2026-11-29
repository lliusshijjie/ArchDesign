cmake_minimum_required(VERSION 3.20)
project(step2_hnsw_search_budget LANGUAGES CXX)

set(DAY02_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-002-hnsw-graph-search/code")
add_executable(hnsw_budget_lab main.cpp budget_sweep.cpp "${DAY02_CODE}/graph_search.cpp")
target_include_directories(hnsw_budget_lab PRIVATE "${DAY02_CODE}")
target_compile_features(hnsw_budget_lab PRIVATE cxx_std_20)
set_target_properties(hnsw_budget_lab PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME width_floor COMMAND hnsw_budget_lab --check-floor)
add_test(NAME query_groups COMMAND hnsw_budget_lab --check-groups)
add_test(NAME recall_plateau COMMAND hnsw_budget_lab --check-plateau)
