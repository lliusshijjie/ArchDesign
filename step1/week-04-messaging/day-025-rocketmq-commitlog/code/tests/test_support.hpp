// test_support.hpp
//
// Day 25 测试组共用断言与消息构造。

#pragma once

#include <string>
#include <vector>

#include "broker.hpp"

namespace archdesign::test {

inline constexpr i64 kEpoch = 1'700'000'000'000LL;

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_commitlog_append();
void test_commitlog_read();
void test_consumequeue_append();
void test_dispatch();
void test_pull();
void test_tag_filter();
void test_index_lookup();
void test_multi_queue();
void test_dispatch_idempotent();
void test_rebuild();
void test_transaction_commit();
void test_transaction_rollback();
void test_delay();
void test_prepared_order();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
