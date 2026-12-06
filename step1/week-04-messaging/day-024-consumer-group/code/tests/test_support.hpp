// test_support.hpp
//
// Day 24 测试组共用断言与 group 构造。

#pragma once

#include <string>
#include <vector>

#include "group_coordinator.hpp"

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

void test_range_assignment();
void test_round_robin();
void test_cooperative();
void test_cooperative_revoked();
void test_join();
void test_sync();
void test_rebalance_add();
void test_leave();
void test_commit_fetch();
void test_generation_fence();
void test_unknown_member();
void test_reset_policy();
void test_heartbeat_expire();
void test_validate();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
