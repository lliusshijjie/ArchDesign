cmake_minimum_required(VERSION 3.16)
project(day044_event_time_watermark LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day044_event_time_watermark is configured for Linux / WSL2")
endif()

add_executable(day044_event_time_watermark
    main.cpp
    watermark_generator.cpp
    tumbling_window_operator.cpp
    watermark_scenarios.cpp
)

target_compile_features(day044_event_time_watermark PRIVATE cxx_std_20)
set_target_properties(day044_event_time_watermark PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day044_event_time_watermark PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day044_out_of_order_window COMMAND day044_event_time_watermark out-of-order)
add_test(NAME day044_allowed_lateness_side_output COMMAND day044_event_time_watermark lateness-side-output)
add_test(NAME day044_multi_channel_idle_watermark COMMAND day044_event_time_watermark multi-channel-idle)
