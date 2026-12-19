cmake_minimum_required(VERSION 3.16)
project(day040_outlier_detection LANGUAGES CXX)

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "day040_outlier_detection is configured for Linux / WSL2")
endif()

add_executable(day040_outlier_detection
    main.cpp
    outlier_detector.cpp
    outlier_scenarios.cpp
)

target_compile_features(day040_outlier_detection PRIVATE cxx_std_20)
set_target_properties(day040_outlier_detection PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_compile_options(day040_outlier_detection PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME day040_consecutive_5xx_eject_and_recover COMMAND day040_outlier_detection eject-recover)
add_test(NAME day040_exponential_backoff_re_eject COMMAND day040_outlier_detection re-eject-backoff)
add_test(NAME day040_max_ejection_percent_and_panic COMMAND day040_outlier_detection max-ejection-panic)
