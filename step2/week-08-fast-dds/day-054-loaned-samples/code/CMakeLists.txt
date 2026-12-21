cmake_minimum_required(VERSION 3.16)
project(day054_loaned_samples LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day054_loaned_samples is configured for Linux / WSL2")
endif()

add_executable(day054_loaned_samples
    main.cpp
    loan_payload_pool.cpp
    loaned_channel.cpp
    loan_scenarios.cpp
)

target_compile_features(day054_loaned_samples PRIVATE cxx_std_20)
set_target_properties(day054_loaned_samples PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day054_loaned_samples PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day054_slot_lifecycle_and_refcount COMMAND day054_loaned_samples lifecycle-refcount)
add_test(NAME day054_delayed_return_pool_exhaustion COMMAND day054_loaned_samples delayed-return)
add_test(NAME day054_discard_loan_and_reuse COMMAND day054_loaned_samples discard-and-reuse)
