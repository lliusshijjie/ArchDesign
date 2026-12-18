cmake_minimum_required(VERSION 3.16)
project(day029_exchange_routing LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day029_exchange_routing is configured for Linux / WSL2")
endif()

add_executable(day029_exchange_routing
    main.cpp
    exchange_router.cpp
    routing_scenarios.cpp
)

target_compile_features(day029_exchange_routing PRIVATE cxx_std_20)
set_target_properties(day029_exchange_routing PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day029_exchange_routing PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day029_direct_vs_topic_matching COMMAND day029_exchange_routing direct-vs-topic)
add_test(NAME day029_dedup_and_topic_wildcards COMMAND day029_exchange_routing dedup-and-wildcards)
add_test(NAME day029_unroutable_mandatory_and_ae COMMAND day029_exchange_routing unroutable-fallback)
