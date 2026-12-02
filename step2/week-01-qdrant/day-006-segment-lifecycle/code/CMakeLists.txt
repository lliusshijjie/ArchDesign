cmake_minimum_required(VERSION 3.20)
project(step2_segment_lifecycle LANGUAGES CXX)

set(DAY01_CODE "${CMAKE_CURRENT_SOURCE_DIR}/../../day-001-exact-top-k/code")
add_executable(segment_lifecycle_lab main.cpp lifecycle_lab.cpp segment_store.cpp "${DAY01_CODE}/top_k.cpp")
target_include_directories(segment_lifecycle_lab PRIVATE "${DAY01_CODE}")
target_compile_features(segment_lifecycle_lab PRIVATE cxx_std_20)
set_target_properties(segment_lifecycle_lab PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME late_mutations COMMAND segment_lifecycle_lab publish)
add_test(NAME newest_version_wins COMMAND segment_lifecycle_lab versions)
add_test(NAME cancellation_keeps_writes COMMAND segment_lifecycle_lab cancel)
