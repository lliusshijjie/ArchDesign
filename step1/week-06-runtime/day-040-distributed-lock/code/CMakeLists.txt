cmake_minimum_required(VERSION 3.20)

project(archdesign_day040 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(day40_dist_lock STATIC
    src/redis_lock.cpp
    src/redlock.cpp
    src/etcd_lock.cpp
    src/fenced_storage.cpp
)
target_include_directories(day40_dist_lock PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(dist_lock_demo
    main.cpp
    demo.cpp
    bench.cpp
    tests/test_support.cpp
    tests/test_registry.cpp
    tests/tests_dist_lock.cpp
)
target_link_libraries(dist_lock_demo PRIVATE day40_dist_lock)
target_include_directories(dist_lock_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if (MSVC)
    target_compile_options(day40_dist_lock PRIVATE /W4 /permissive-)
    target_compile_options(dist_lock_demo PRIVATE /W4 /permissive-)
else()
    target_compile_options(day40_dist_lock PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(dist_lock_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

set(DAY40_TEST_CASES
    redis_set_nx_px_mutual_exclusion
    redis_unsafe_unlock_deletes_other_owner
    redis_safe_owner_checked_unlock
    redis_watchdog_renewal
    redlock_quorum_acquire_and_release
    redlock_validity_window_expired
    redlock_clock_jump_breaks_safety
    gc_pause_corrupts_unfenced_storage
    etcd_lease_and_keepalive
    etcd_txn_monotonic_fencing_token
    etcd_lease_revoke_releases_lock
    fenced_storage_blocks_stale_gc_pause
    fenced_storage_allows_same_owner_multiple_writes
    end_to_end
)

foreach(case IN LISTS DAY40_TEST_CASES)
    add_test(NAME dlock_${case} COMMAND dist_lock_demo --case ${case})
endforeach()
