// bench.cpp
//
// 基准：5k 写入 + 快照压缩 + 50k LeaseRead vs 5k ReadIndex。

#include <chrono>
#include <cstddef>
#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {
using Clock = std::chrono::steady_clock;

std::size_t elapsed_us(Clock::time_point start) {
    return static_cast<std::size_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}
}  // namespace

void run_bench() {
    constexpr int kWrites = 5'000;
    constexpr int kLeaseReads = 50'000;
    constexpr int kReadIndexes = 5'000;

    RaftCluster cluster(3, 10, 100);
    (void)cluster.run_until_leader(20);
    const NodeId lid = cluster.leader();

    const auto t0 = Clock::now();
    for (int i = 0; i < kWrites; ++i) {
        (void)cluster.propose("SET k" + std::to_string(i) + " v" + std::to_string(i));
    }
    cluster.tick();
    cluster.tick();
    const auto write_us = elapsed_us(t0);

    const auto t1 = Clock::now();
    (void)cluster.node(lid).take_snapshot();
    const auto snap_us = elapsed_us(t1);

    cluster.reset_counters();
    const auto t2 = Clock::now();
    int lease_ok = 0;
    for (int i = 0; i < kLeaseReads; ++i) {
        if (cluster.lease_read(lid, "k" + std::to_string(i % kWrites)).status == ReadStatus::Ok) {
            ++lease_ok;
        }
    }
    const auto lease_us = elapsed_us(t2);
    const auto lease_rpcs = cluster.read_rpc_count();

    cluster.reset_counters();
    const auto t3 = Clock::now();
    int ri_ok = 0;
    for (int i = 0; i < kReadIndexes; ++i) {
        if (cluster.read_index(lid, "k" + std::to_string(i % kWrites)).status == ReadStatus::Ok) {
            ++ri_ok;
        }
    }
    const auto ri_us = elapsed_us(t3);
    const auto ri_rpcs = cluster.read_rpc_count();

    std::cout << "== Day 30 Bench ==\n"
              << "  " << kWrites << " writes: " << write_us << "us\n"
              << "  snapshot compact: " << snap_us << "us (snap_idx="
              << cluster.node(lid).snapshot_index() << ")\n"
              << "  " << kLeaseReads << " LeaseReads: " << lease_us << "us (ok=" << lease_ok
              << ", rpcs=" << lease_rpcs << ")\n"
              << "  " << kReadIndexes << " ReadIndex: " << ri_us << "us (ok=" << ri_ok
              << ", rpcs=" << ri_rpcs << ")\n";
}

}  // namespace archdesign::test
