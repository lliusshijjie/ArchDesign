// tests_sim.cpp
//
// Day 51 确定性模拟测试 14 项单元测试。

#include <set>
#include <string>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

void test_sim_deterministic_replay_identical() {
    auto run_once = [](std::uint64_t seed) {
        SimEngine eng(seed);
        std::vector<int> trace;
        for (int i = 0; i < 10; ++i) {
            const Ms delay = eng.rand_range(1, 20);
            eng.schedule_after(delay, [&, i]() { trace.push_back(i); });
        }
        eng.run_all();
        return trace;
    };

    const auto a = run_once(42);
    const auto b = run_once(42);
    check(a == b && a.size() == 10, "same seed produces identical event trace");
}

void test_sim_different_seeds_explore_paths() {
    auto run_digest = [](std::uint64_t seed) {
        SimEngine eng(seed);
        std::uint64_t h = 0;
        for (int i = 0; i < 8; ++i) {
            const Ms d = eng.rand_range(1, 100);
            eng.schedule_after(d, [&, d]() { h = h * 31 + static_cast<std::uint64_t>(d); });
        }
        eng.run_all();
        return h;
    };

    std::set<std::uint64_t> digests;
    for (std::uint64_t s = 1; s <= 10; ++s) {
        digests.insert(run_digest(s));
    }
    check(digests.size() >= 8, "different seeds explore distinct schedules");
}

void test_sim_network_drop_and_dup() {
    SimEngine eng(7);
    NetConfig cfg;
    cfg.min_delay_ms = 1;
    cfg.max_delay_ms = 3;
    cfg.drop_rate = 0.3;
    cfg.dup_rate = 0.5;
    SimNetwork net(eng, cfg);

    int received = 0;
    net.register_node(1, [&](NodeId, const std::string&) { ++received; });
    for (int i = 0; i < 200; ++i) {
        net.send(0, 1, "ping");
    }
    eng.run_all();

    check(net.dropped_count() > 20 && net.dropped_count() < 100, "drop rate exercised");
    check(net.duplicated_count() > 30, "dup rate exercised");
    check(static_cast<std::size_t>(received) == net.delivered_count(),
          "delivery counter matches handler invocations");
    check(net.delivered_count() == net.sent_count() - net.dropped_count() + net.duplicated_count(),
          "accounting invariant holds");
}

void test_sim_network_reordering() {
    SimEngine eng(99);
    NetConfig cfg;
    cfg.min_delay_ms = 1;
    cfg.max_delay_ms = 30;
    SimNetwork net(eng, cfg);

    std::vector<int> order;
    net.register_node(1, [&](NodeId, const std::string& p) { order.push_back(std::stoi(p)); });
    for (int i = 0; i < 20; ++i) {
        net.send(0, 1, std::to_string(i));
    }
    eng.run_all();

    check(order.size() == 20, "all 20 messages delivered");
    bool reordered = false;
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (order[i] != static_cast<int>(i)) {
            reordered = true;
            break;
        }
    }
    check(reordered, "variable delay reorders messages");
}

void test_sim_network_asymmetric_partition() {
    SimEngine eng(1);
    SimNetwork net(eng, {1, 2, 0.0, 0.0});
    int got_a = 0, got_b = 0;
    net.register_node(0, [&](NodeId, const std::string&) { ++got_a; });
    net.register_node(1, [&](NodeId, const std::string&) { ++got_b; });

    net.block(0, 1);
    net.send(0, 1, "blocked");
    net.send(1, 0, "allowed");
    eng.run_all();
    check(got_b == 0 && got_a == 1 && net.blocked_count() == 1,
          "asymmetric partition drops only 0->1");

    net.heal_all();
    net.send(0, 1, "healed");
    eng.run_all();
    check(got_b == 1, "heal restores connectivity");
}

void test_failpoint_once_and_every_n() {
    FailpointRegistry fp;
    fp.enable_once("disk_flush", FailAction::ReturnError);
    check(fp.check("disk_flush") == FailAction::ReturnError, "once fires first time");
    check(fp.check("disk_flush") == FailAction::None, "once silent second time");
    check(fp.hit_count("disk_flush") == 2 && fp.trigger_count("disk_flush") == 1,
          "once hit/trigger counts accurate");

    fp.enable_every_n("rpc_send", 3, FailAction::Delay);
    check(fp.check("rpc_send") == FailAction::None, "hit 1");
    check(fp.check("rpc_send") == FailAction::None, "hit 2");
    check(fp.check("rpc_send") == FailAction::Delay, "hit 3 triggers");
    check(fp.check("rpc_send") == FailAction::None, "hit 4");
    check(fp.check("rpc_send") == FailAction::None, "hit 5");
    check(fp.check("rpc_send") == FailAction::Delay, "hit 6 triggers");
    check(fp.trigger_count("rpc_send") == 2, "every_n triggered twice");
}

void test_failpoint_crash_and_error() {
    FailpointRegistry fp;
    fp.enable_always("wal_sync", FailAction::Crash);
    check(fp.check("wal_sync") == FailAction::Crash, "always triggers crash");
    check(fp.check("wal_sync") == FailAction::Crash, "always triggers again");
    fp.disable("wal_sync");
    check(fp.check("wal_sync") == FailAction::None, "disabled failpoint returns None");
    check(fp.check("unregistered") == FailAction::None, "unknown failpoint returns None");
}

void test_checker_sequential_linearizable() {
    LinearizabilityChecker checker;
    std::vector<OpRecord> hist = {
        {1, OpKind::Write, 10, 0, 0, 5},
        {2, OpKind::Read, 0, 10, 6, 9},
        {3, OpKind::Write, 20, 0, 10, 15},
        {4, OpKind::Read, 0, 20, 16, 20},
    };
    auto res = checker.check(hist, 0);
    check(res.ok && res.witness_order.size() == 4, "valid sequential history passes");
}

void test_checker_concurrent_overlap_linearizable() {
    LinearizabilityChecker checker;
    // W(1) 与 R(0)、R(1) 并发重叠，可线性化顺序为 R(0) -> W(1) -> R(1)。
    std::vector<OpRecord> hist = {
        {1, OpKind::Write, 1, 0, 0, 10},
        {2, OpKind::Read, 0, 1, 2, 8},
        {3, OpKind::Read, 0, 0, 3, 9},
    };
    auto res = checker.check(hist, 0);
    check(res.ok, "concurrent overlapping reads linearized around write");
}

void test_checker_detects_stale_read_violation() {
    LinearizabilityChecker checker;
    std::vector<OpRecord> hist = {
        {1, OpKind::Write, 1, 0, 0, 5},
        {2, OpKind::Read, 0, 1, 6, 8},
        {3, OpKind::Read, 0, 0, 9, 12},  // 陈旧读
    };
    auto res = checker.check(hist, 0);
    check(!res.ok, "stale read after completed write rejected");
}

void test_checker_detects_value_inversion() {
    LinearizabilityChecker checker;
    // 两个非重叠写先后发生：W(1) 完成于 5，W(2) 开始于 6；随后先读到 2 再读到 1 是非法的。
    std::vector<OpRecord> hist = {
        {1, OpKind::Write, 1, 0, 0, 5},
        {2, OpKind::Write, 2, 0, 6, 10},
        {3, OpKind::Read, 0, 2, 11, 14},
        {4, OpKind::Read, 0, 1, 15, 18},
    };
    auto res = checker.check(hist, 0);
    check(!res.ok, "value inversion detected");
}

void test_seed_sweep_finds_buggy_replicator() {
    std::uint64_t failing_seed = 0;
    for (std::uint64_t seed = 1; seed <= 30; ++seed) {
        auto rep = run_replicated_register_sim(seed, true);
        if (!rep.check.ok) {
            failing_seed = seed;
            break;
        }
    }
    check(failing_seed != 0, "seed sweep detects stale-read bug within seeds 1..30");
}

void test_failing_seed_reproduces_deterministically() {
    std::uint64_t failing_seed = 0;
    SimulationReport first;
    for (std::uint64_t seed = 1; seed <= 30; ++seed) {
        auto rep = run_replicated_register_sim(seed, true);
        if (!rep.check.ok) {
            failing_seed = seed;
            first = rep;
            break;
        }
    }
    check(failing_seed != 0, "found failing seed");
    auto second = run_replicated_register_sim(failing_seed, true);
    check(!second.check.ok, "replay fails identically");
    check(first.trace_digest == second.trace_digest, "trace digest matches identically");
    check(first.history.size() == second.history.size(), "history size matches identically");
}

void test_fixed_replicator_passes_all_seeds() {
    for (std::uint64_t seed = 1; seed <= 50; ++seed) {
        auto rep = run_replicated_register_sim(seed, false);
        check(rep.check.ok, "fixed replicator must pass seed " + std::to_string(seed));
    }
}

}  // namespace archdesign::test
