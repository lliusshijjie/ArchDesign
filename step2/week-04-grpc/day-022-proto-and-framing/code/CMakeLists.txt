cmake_minimum_required(VERSION 3.16)
project(day022_proto_and_framing LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day022_proto_and_framing requires Linux socketpair (run on Linux or WSL2)")
endif()

find_package(Threads REQUIRED)

add_executable(day022_proto_and_framing
    main.cpp
    proto_wire.cpp
    grpc_lpm.cpp
    http2_framing.cpp
    framing_scenarios.cpp
)

target_compile_features(day022_proto_and_framing PRIVATE cxx_std_20)
set_target_properties(day022_proto_and_framing PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day022_proto_and_framing PRIVATE -Wall -Wextra)
target_link_libraries(day022_proto_and_framing PRIVATE Threads::Threads)

enable_testing()
add_test(NAME day022_split_across_data_frames COMMAND day022_proto_and_framing split-data)
add_test(NAME day022_coalesced_and_interleaved_streams COMMAND day022_proto_and_framing coalesced-streams)
add_test(NAME day022_limits_compression_and_truncation COMMAND day022_proto_and_framing limits-and-errors)
