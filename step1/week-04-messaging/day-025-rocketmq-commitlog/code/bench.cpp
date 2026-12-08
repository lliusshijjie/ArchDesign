// bench.cpp
//
// 小基准：CommitLog 追加、CQ 分发、按 queue 拉取、索引查询、重建。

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
    constexpr int kMessages = 100'000;
    Broker broker;

    const auto put_start = Clock::now();
    for (int i = 0; i < kMessages; ++i) {
        (void)broker.put("orders", i % 8, "key-" + std::to_string(i), "A",
                         "payload-0123456789abcdef", kEpoch + i);
    }
    const auto put_us = elapsed_us(put_start);
    std::cout << "== put ==\n"
              << "  " << kMessages << " 条：" << put_us << "us；commitlog bytes="
              << broker.commitlog_bytes() << "；CQ total=" << broker.consumequeue_total()
              << "\n\n";

    const auto pull_start = Clock::now();
    const auto pulled = broker.pull("orders", 0, 0, 10'000);
    const auto pull_us = elapsed_us(pull_start);
    std::cout << "== pull ==\n"
              << "  queue0 前 10000 条：" << pull_us << "us，实际=" << pulled.size() << "\n\n";

    const auto query_start = Clock::now();
    const auto found = broker.query("key-50000");
    const auto query_us = elapsed_us(query_start);
    std::cout << "== query ==\n"
              << "  key-50000：" << query_us << "us，命中=" << found.size() << "\n\n";

    const auto rebuild_start = Clock::now();
    broker.rebuild_consume_queue();
    const auto rebuild_us = elapsed_us(rebuild_start);
    std::cout << "== rebuild ==\n"
              << "  从 CommitLog 重建 CQ：" << rebuild_us
              << "us；CQ total=" << broker.consumequeue_total() << "\n";
}

}  // namespace archdesign::test
