// test_support.hpp
//
// Day 27 测试组共用断言与 pipeline 构造。

#pragma once

#include <string>
#include <vector>

#include "consumer.hpp"
#include "outbox_publisher.hpp"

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

void test_outbox_atomic();
void test_outbox_publish();
void test_outbox_crash_duplicate();
void test_consumer_apply();
void test_consumer_duplicate();
void test_consumer_ack();
void test_transient_retry();
void test_poison_dlq();
void test_crash_after_apply();
void test_ordering();
void test_inbox_window();
void test_metrics();
void test_multi_order();
void test_missing_order_dlq();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
