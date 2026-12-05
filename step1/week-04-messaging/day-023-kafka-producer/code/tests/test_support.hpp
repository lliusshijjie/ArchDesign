// test_support.hpp
//
// Day 23 测试组共用断言、构造 Producer 的工具。

#pragma once

#include <string>
#include <vector>

#include "producer.hpp"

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

void test_batch_accumulate();
void test_linger();
void test_flush();
void test_partitions();
void test_acks();
void test_retry_success();
void test_retry_exhausted();
void test_idempotent_duplicate();
void test_non_idempotent_duplicate();
void test_out_of_order();
void test_buffer_full();
void test_batch_full_ready();
void test_order_preserved();
void test_partition_for();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
