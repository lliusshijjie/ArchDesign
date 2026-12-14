// test_support.hpp
//
// Day 28 测试组共用断言与 Broker 构造。

#pragma once

#include <stdexcept>
#include <string>
#include <vector>

#include "broker.hpp"

namespace archdesign::test {

inline constexpr i64 kEpoch = 1'700'000'000'000LL;

void check(bool condition, const std::string& message);

template <class Fn>
void expect_throw(Fn&& fn, const std::string& needle, const std::string& message) {
    try {
        fn();
    } catch (const std::exception& ex) {
        const std::string text = ex.what();
        check(text.find(needle) != std::string::npos,
              message + ": expected '" + needle + "' in '" + text + "'");
        return;
    }
    throw std::runtime_error(message + ": expected an exception");
}

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_partition_for();
void test_produce_offsets();
void test_segment_roll();
void test_segment_index();
void test_log_read();
void test_fetch_ack();
void test_redeliver_unacked();
void test_multiple_groups();
void test_retention();
void test_offset_out_of_range();
void test_truncate();
void test_rebuild();
void test_multi_topic();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
