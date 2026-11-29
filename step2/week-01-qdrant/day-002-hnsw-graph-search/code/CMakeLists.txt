cmake_minimum_required(VERSION 3.20)
project(step2_hnsw_graph_search LANGUAGES CXX)

add_executable(hnsw_search_lab main.cpp scenarios.cpp graph_search.cpp)
target_compile_features(hnsw_search_lab PRIVATE cxx_std_20)
set_target_properties(hnsw_search_lab PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME layered_entry COMMAND hnsw_search_lab layers)
add_test(NAME detour COMMAND hnsw_search_lab detour)
add_test(NAME disconnected_graph COMMAND hnsw_search_lab disconnected)
add_test(NAME frontier_cutoff COMMAND hnsw_search_lab cutoff)
add_test(NAME result_limits COMMAND hnsw_search_lab limits)
