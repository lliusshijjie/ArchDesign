// test_support.hpp
//
// Day 22 测试组共用断言与构造 Log 的工具。

#pragma once

#include <string>
#include <vector>

#include "log.hpp"

namespace archdesign::test {

inline constexpr std::int64_t kEpoch = 1'700'000'000'000LL;

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_append_offsets();
void test_segment_roll();
void test_index_sparse();
void test_index_lookup();
void test_read_basic();
void test_read_across_segments();
void test_read_limits();
void test_truncate();
void test_retention();
void test_empty_log();
void test_index_large();
void test_zero_copy();
void test_buffered_copy();
void test_segment_info();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
