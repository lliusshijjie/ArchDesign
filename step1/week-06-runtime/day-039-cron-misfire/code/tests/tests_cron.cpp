// tests_cron.cpp
//
// 验证 Cron 解析、闰年日历转换、Misfire 策略、并发策略与分布式槽位去重/接管。

#include "test_support.hpp"

namespace archdesign::test {

void test_cron_parse_star_and_step() {
    auto expr = CronExpr::parse("*/15 * * * *");
    check(expr.has_value(), "parsed */15");
    const EpochMin base = to_epoch_min(2026, 1, 1, 10, 0);
    check(expr->matches(base), "10:00 matches");
    check(!expr->matches(base + 5), "10:05 does not match");
    check(expr->next_fire_after(base) == base + 15, "next is 10:15");
}

void test_cron_parse_range_and_list() {
    auto expr = CronExpr::parse("0,30 9-11 * * 1-5");
    check(expr.has_value(), "parsed range and list");
    const EpochMin thu = to_epoch_min(2026, 1, 1, 9, 30);  // 2026-01-01 Thursday (dow=4)
    const EpochMin sat = to_epoch_min(2026, 1, 3, 9, 30);  // Saturday (dow=6)
    check(expr->matches(thu), "Thu 09:30 matches");
    check(!expr->matches(sat), "Sat excluded");
}

void test_cron_parse_invalid_rejected() {
    check(!CronExpr::parse("* * *").has_value(), "too few fields");
    check(!CronExpr::parse("60 * * * *").has_value(), "minute out of range");
    check(!CronExpr::parse("*/0 * * * *").has_value(), "zero step rejected");
    check(!CronExpr::parse("10-5 * * * *").has_value(), "inverted range rejected");
}

void test_calendar_leap_year_and_month_end() {
    const EpochMin feb28 = to_epoch_min(2024, 2, 28, 23, 59);
    const DateTime feb29 = to_date_time(feb28 + 1);
    check(feb29.year == 2024 && feb29.month == 2 && feb29.day == 29, "2024 is leap year");

    const EpochMin non_leap = to_epoch_min(2026, 2, 28, 23, 59);
    const DateTime mar1 = to_date_time(non_leap + 1);
    check(mar1.year == 2026 && mar1.month == 3 && mar1.day == 1, "2026 skips Feb 29");
}

void test_misfire_fire_all_catchup() {
    TriggerStore store;
    CronScheduler sched("n1", store);
    const EpochMin start = to_epoch_min(2026, 1, 1, 0, 0);
    JobSpec spec{"j", "*/5 * * * *", MisfirePolicy::Ignore, ConcurrencyPolicy::Allow, 1, 0, 5, 100};
    check(sched.register_job(spec, start), "registered");

    const auto runs = sched.tick(start + 20);  // 错过 5, 10, 15, 20
    check(runs.size() == 4, "Ignore policy catches up all 4 missed runs");
}

void test_misfire_fire_once_coalesce() {
    TriggerStore store;
    CronScheduler sched("n1", store);
    const EpochMin start = to_epoch_min(2026, 1, 1, 0, 0);
    JobSpec spec{"j", "*/5 * * * *", MisfirePolicy::FireOnceNow, ConcurrencyPolicy::Allow, 1, 0, 5, 100};
    check(sched.register_job(spec, start), "registered");

    const auto runs = sched.tick(start + 22);
    check(runs.size() == 1 && runs[0].scheduled_min == start + 20, "coalesced to latest slot");
}

void test_misfire_do_nothing_skip() {
    TriggerStore store;
    CronScheduler sched("n1", store);
    const EpochMin start = to_epoch_min(2026, 1, 1, 0, 0);
    JobSpec spec{"j", "*/5 * * * *", MisfirePolicy::DoNothing, ConcurrencyPolicy::Allow, 1, 0, 5, 100};
    check(sched.register_job(spec, start), "registered");

    check(sched.tick(start + 23).empty(), "DoNothing skips stale misfires");
    const auto fresh = sched.tick(start + 25);
    check(fresh.size() == 1 && fresh[0].scheduled_min == start + 25, "fresh slot fires normally");
}

void test_starting_deadline_drops_stale() {
    TriggerStore store;
    CronScheduler sched("n1", store);
    const EpochMin start = to_epoch_min(2026, 1, 1, 0, 0);
    JobSpec spec{"j", "*/10 * * * *", MisfirePolicy::FireOnceNow, ConcurrencyPolicy::Allow, 1, 2, 5, 100};
    check(sched.register_job(spec, start), "registered");

    check(sched.tick(start + 25).empty(), "5min late exceeds startingDeadline=2min");
    const auto ok = sched.tick(start + 31);
    check(ok.size() == 1, "1min late within deadline");
}

void test_concurrency_allow() {
    TriggerStore store;
    CronScheduler sched("n1", store);
    const EpochMin start = to_epoch_min(2026, 1, 1, 0, 0);
    JobSpec spec{"j", "*/5 * * * *", MisfirePolicy::FireOnceNow, ConcurrencyPolicy::Allow, 1, 0, 30, 100};
    check(sched.register_job(spec, start), "registered");

    check(sched.tick(start + 5).size() == 1, "run 1 started");
    check(sched.tick(start + 10).size() == 1, "run 2 allowed concurrently");
}

void test_concurrency_forbid() {
    TriggerStore store;
    CronScheduler sched("n1", store);
    const EpochMin start = to_epoch_min(2026, 1, 1, 0, 0);
    JobSpec spec{"j", "*/5 * * * *", MisfirePolicy::FireOnceNow, ConcurrencyPolicy::Forbid, 1, 0, 30, 100};
    check(sched.register_job(spec, start), "registered");

    const auto r1 = sched.tick(start + 5);
    check(r1.size() == 1, "run 1 started");
    check(sched.tick(start + 10).empty(), "run 2 forbidden while run 1 active");

    check(sched.complete(r1[0]), "run 1 completed");
    check(sched.tick(start + 15).size() == 1, "run 3 allowed after run 1 completes");
}

void test_concurrency_replace() {
    TriggerStore store;
    CronScheduler sched("n1", store);
    const EpochMin start = to_epoch_min(2026, 1, 1, 0, 0);
    JobSpec spec{"j", "*/5 * * * *", MisfirePolicy::FireOnceNow, ConcurrencyPolicy::Replace, 1, 0, 30, 100};
    check(sched.register_job(spec, start), "registered");

    const auto r1 = sched.tick(start + 5);
    const auto r2 = sched.tick(start + 10);
    check(r1.size() == 1 && r2.size() == 1, "new run replaced old");
    check(store.get_run("j", start + 5)->state == RunState::Cancelled, "old run cancelled");
}

void test_distributed_dedup_two_schedulers() {
    TriggerStore store;
    CronScheduler s1("node-a", store);
    CronScheduler s2("node-b", store);
    const EpochMin start = to_epoch_min(2026, 1, 1, 0, 0);
    JobSpec spec{"bill", "*/5 * * * *", MisfirePolicy::FireOnceNow, ConcurrencyPolicy::Allow, 1, 0, 10, 100};
    check(s1.register_job(spec, start) && s2.register_job(spec, start), "both registered");

    const auto r1 = s1.tick(start + 5);
    const auto r2 = s2.tick(start + 5);
    check(r1.size() == 1 && r2.empty(), "only one scheduler claimed the unique slot");
}

void test_lease_expiry_takeover_and_fencing() {
    TriggerStore store;
    const EpochMin slot = to_epoch_min(2026, 1, 1, 1, 0);
    const auto old_run = store.claim_slot("etl", slot, "node-a", 5, slot);
    check(old_run.has_value() && old_run->attempt == 1, "node-a owns slot");

    // 租约过期前 node-b 无法抢占。
    check(!store.claim_slot("etl", slot, "node-b", 5, slot + 4).has_value(), "still leased");

    // 租约过期后 node-b 接管并拿到更高 fencing token。
    const auto new_run = store.claim_slot("etl", slot, "node-b", 5, slot + 5);
    check(new_run.has_value() && new_run->attempt == 2 &&
              new_run->fencing_token > old_run->fencing_token,
          "node-b took over with higher token");

    // 旧节点迟到的 complete 必须被拒绝。
    check(!store.complete_run("etl", slot, "node-a", old_run->fencing_token),
          "stale owner completion rejected by fencing token");
    check(store.complete_run("etl", slot, "node-b", new_run->fencing_token),
          "new owner completion accepted");
}

void test_end_to_end() {
    TriggerStore store;
    CronScheduler a("a", store);
    CronScheduler b("b", store);
    const EpochMin start = to_epoch_min(2026, 6, 1, 12, 0);
    JobSpec spec{"report", "*/10 * * * *", MisfirePolicy::FireOnceNow, ConcurrencyPolicy::Forbid, 1, 0, 5, 100};
    check(a.register_job(spec, start) && b.register_job(spec, start), "registered");

    const auto ra = a.tick(start + 10);
    check(ra.size() == 1 && b.tick(start + 10).empty(), "deduped at 12:10");
    // a 假死，租约于 12:15 过期，b 接管 12:10 槽位并完成。
    const auto takeover = store.claim_slot("report", start + 10, "b", 5, start + 16);
    check(takeover.has_value(), "b took over expired run");
    check(!a.complete(ra[0]), "a blocked by fencing");
    check(b.complete(*takeover), "b succeeded");
}

}  // namespace archdesign::test
