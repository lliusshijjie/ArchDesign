// test_support.hpp
//
// Day 20 测试组共用：断言、构造字段、按 ID 找 entry/group 结果。

#pragma once

#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "broker.hpp"
#include "common.hpp"
#include "id.hpp"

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

std::vector<Field> fields(std::initializer_list<std::pair<std::string, std::string>> values);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_id();
void test_xadd_read();
void test_xadd_order();
void test_trim();
void test_group_read();
void test_group_start_last();
void test_ack();
void test_pending_summary();
void test_read_pending();
void test_autoclaim();
void test_autoclaim_deleted();
void test_xclaim();
void test_noack();
void test_groups_info();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
