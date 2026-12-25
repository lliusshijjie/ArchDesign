// test_support.hpp
//
// Day 46 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "adaptive_limiter.hpp"
#include "reactive_stream.hpp"
#include "shedding_queue.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_reactive_demand_bounds_delivery();
void test_reactive_incremental_demand_and_complete();
void test_bounded_queue_drop_tail();
void test_bounded_queue_drop_head();
void test_priority_shedding_protects_critical();
void test_deadline_expiry_sheds_doomed_work();
void test_codel_passes_transient_burst();
void test_codel_sheds_standing_queue();
void test_vegas_increases_limit_when_healthy();
void test_vegas_decreases_limit_on_queueing();
void test_gradient_limiter_tracks_rtt_ratio();
void test_limiter_rejects_above_concurrency();
void test_littles_law_overload_protection();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
