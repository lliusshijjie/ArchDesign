// bench.cpp
//
// 小基准：追加、按 offset 读、索引二分、零拷贝计数模型。

#include <chrono>
#include <cstddef>
#include <iostream>
#include <string>

#include "tests/test_support.hpp"
#include "transfer.hpp"

namespace archdesign::test {

namespace {
using Clock = std::chrono::steady_clock;

std::size_t elapsed_us(Clock::time_point start) {
    return static_cast<std::size_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}
}  // namespace

void run_bench() {
    constexpr int kRecords = 100'000;
    LogConfig config;
    config.segment_max_bytes = 64 * 1024;
    config.index_interval_bytes = 4096;
    Log log(config);

    const auto append_start = Clock::now();
    for (int i = 0; i < kRecords; ++i) {
        (void)log.append("key-" + std::to_string(i), "payload-0123456789abcdef", kEpoch + i);
    }
    const auto append_us = elapsed_us(append_start);
    std::cout << "== append ==\n"
              << "  " << kRecords << " 条：" << append_us << "us；segments="
              << log.segment_count() << "；bytes=" << log.total_bytes() << "\n\n";

    const auto read_start = Clock::now();
    const auto records = log.read(50'000, 10'000);
    const auto read_us = elapsed_us(read_start);
    std::cout << "== read ==\n"
              << "  offset=50000 读 10000 条：" << read_us << "us，实际=" << records.size()
              << "\n\n";

    OffsetIndex index(4096);
    for (Offset i = 0; i < kRecords; i += 100) (void)index.append(i, static_cast<u64>(i * 100));
    const auto lookup_start = Clock::now();
    for (int i = 0; i < 1'000'000; ++i) (void)index.lookup((i * 97) % kRecords);
    const auto lookup_us = elapsed_us(lookup_start);
    std::cout << "== sparse index ==\n"
              << "  1,000,000 次 lookup：" << lookup_us << "us；entries=" << index.size()
              << "\n\n";

    const auto zero = zero_copy_send(static_cast<u64>(log.total_bytes()));
    std::cout << "== transfer ==\n"
              << "  bytes=" << zero.bytes << "，cpu_data_copies=" << zero.cpu_data_copies
              << "，syscalls=" << zero.syscalls << "\n";
}

}  // namespace archdesign::test
