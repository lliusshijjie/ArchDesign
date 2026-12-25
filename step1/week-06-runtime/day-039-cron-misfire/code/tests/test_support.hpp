// test_support.hpp
//
// Day 39 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "cron_expr.hpp"
#include "cron_scheduler.hpp"
#include "trigger_store.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_cron_parse_star_and_step();
void test_cron_parse_range_and_list();
void test_cron_parse_invalid_rejected();
void test_calendar_leap_year_and_month_end();
void test_misfire_fire_all_catchup();
void test_misfire_fire_once_coalesce();
void test_misfire_do_nothing_skip();
void test_starting_deadline_drops_stale();
void test_concurrency_allow();
void test_concurrency_forbid();
void test_concurrency_replace();
void test_distributed_dedup_two_schedulers();
void test_lease_expiry_takeover_and_fencing();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
