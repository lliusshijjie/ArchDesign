// test_support.hpp
//
// Day 26 测试组共用断言与配置。

#pragma once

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

void test_bookie();
void test_ledger_quorum();
void test_ledger_failure();
void test_ledger_failover();
void test_managed_roll();
void test_position_read();
void test_publish_receive();
void test_ack();
void test_redeliver();
void test_independent_cursors();
void test_tiered_offload();
void test_tiered_read();
void test_read_from();
void test_multi_topic();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
