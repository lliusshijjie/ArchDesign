cmake_minimum_required(VERSION 3.20)
project(step2_vector_search_review LANGUAGES CXX)

set(DAY02_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-002-hnsw-graph-search/code")
set(DAY04_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-004-payload-filtering/code")
add_executable(vector_search_lab
    main.cpp search_lab.cpp scenarios.cpp
    "${DAY02_CODE}/graph_search.cpp"
    "${DAY04_CODE}/payload_index.cpp")
target_include_directories(vector_search_lab PRIVATE "${DAY02_CODE}" "${DAY04_CODE}")
target_compile_features(vector_search_lab PRIVATE cxx_std_20)
set_target_properties(vector_search_lab PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME exact_and_adaptive_baseline COMMAND vector_search_lab baseline)
add_test(NAME candidate_budget_regression COMMAND vector_search_lab budget)
add_test(NAME filtered_graph_regression COMMAND vector_search_lab filter)
