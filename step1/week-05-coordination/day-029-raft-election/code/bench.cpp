// bench.cpp
//
// 小基准：3 节点复制吞吐。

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
    constexpr int kCommands = 10'000;
    RaftCluster cluster(3);
    (void)cluster.run_until_leader(20);

    const auto start = Clock::now();
    for (int i = 0; i < kCommands; ++i) {
        (void)cluster.propose("cmd-" + std::to_string(i));
        cluster.tick();
    }
    const auto us = elapsed_us(start);
    const NodeId leader = cluster.leader();
    std::cout << "== replicate ==\n"
              << "  " << kCommands << " 条命令：" << us << "us；last="
              << cluster.node(leader).last_log_index() << "；commit="
              << cluster.node(leader).commit_index() << "\n";

    const auto followers = cluster.node((leader + 1) % 3);
    std::cout << "  follower last=" << followers.last_log_index()
              << "，commit=" << followers.commit_index() << "\n";
}

}  // namespace archdesign::test
