cmake_minimum_required(VERSION 3.20)
project(step2_quantization_rescore LANGUAGES CXX)

set(DAY01_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-001-exact-top-k/code")
add_executable(quantization_lab main.cpp quantization_lab.cpp scalar_index.cpp "${DAY01_CODE}/top_k.cpp")
target_include_directories(quantization_lab PRIVATE "${DAY01_CODE}")
target_compile_features(quantization_lab PRIVATE cxx_std_20)
set_target_properties(quantization_lab PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME quantized_ordering COMMAND quantization_lab ordering)
add_test(NAME rerank_candidate_coverage COMMAND quantization_lab coverage)
add_test(NAME calibration_clipping COMMAND quantization_lab clipping)
