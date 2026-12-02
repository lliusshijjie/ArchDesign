#include "incremental_dict.hpp"
#include "tests/test_support.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <vector>

namespace archdesign::test {

namespace {

using Clock = std::chrono::steady_clock;

std::size_t elapsed_ns(Clock::time_point start) {
    return static_cast<std::size_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}

}  // namespace

void run_bench() {
    constexpr int kCount = 200000;
    IncrementalDict dict;
    std::vector<std::size_t> samples;
    samples.reserve(kCount);

    for (int i = 0; i < kCount; ++i) {
        const auto start = Clock::now();
        dict.insert(key_of(i), value_of(i));
        samples.push_back(elapsed_ns(start));
    }
    std::sort(samples.begin(), samples.end());

    const auto stats = dict.stats();
    auto percentile = [&samples](double p) {
        const auto index = static_cast<std::size_t>(p * static_cast<double>(samples.size() - 1));
        return samples[index];
    };

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "inserts             = " << kCount << '\n'
              << "slots               = " << stats.slots[0] << " -> " << stats.slots[1] << '\n'
              << "entries             = " << dict.size() << '\n'
              << "rehashing           = " << (dict.rehashing() ? "yes" : "no") << '\n'
              << "buckets moved       = " << stats.buckets_moved << '\n'
              << "entries moved       = " << stats.entries_moved << '\n'
              << "empty buckets skip  = " << stats.empty_buckets_skipped << '\n'
              << "max buckets / step  = " << stats.max_buckets_per_step << '\n'
              << "max step time       = " << stats.max_step_time_ns / 1000.0 << " us\n"
              << "avg step time       = "
              << (stats.steps == 0 ? 0.0
                                   : static_cast<double>(stats.step_time_ns) /
                                         static_cast<double>(stats.steps) / 1000.0)
              << " us\n"
              << "insert p50 / p99    = " << percentile(0.50) / 1000.0 << " / "
              << percentile(0.99) / 1000.0 << " us\n"
              << "insert max          = " << static_cast<double>(samples.back()) / 1000.0
              << " us\n";

    // 一次只搬一桶地排空，看看“最后一个 step”有多贵：
    // 它除了搬桶，还要把旧表的桶全部析构掉。
    std::size_t final_step_ns = 0;
    while (dict.rehashing()) {
        const auto start = Clock::now();
        dict.rehash_buckets(1);
        if (!dict.rehashing()) {
            final_step_ns = elapsed_ns(start);
        }
    }
    std::cout << "final step          = " << static_cast<double>(final_step_ns) / 1000.0
              << " us (frees the old table)\n";

    // 对照组：把同样多的桶一次性搬完，看“停世界”版本的停顿。
    const std::size_t slots = dict.slots(0);
    if (dict.expand(slots * 2)) {
        const auto start = Clock::now();
        dict.full_rehash_now();
        const std::size_t full_ns = elapsed_ns(start);
        std::cout << "stop-the-world      = " << static_cast<double>(full_ns) / 1e6 << " ms ("
                  << slots << " buckets, one shot)\n";
    }
}

}  // namespace archdesign::test
