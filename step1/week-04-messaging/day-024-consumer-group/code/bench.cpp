// bench.cpp
//
// 小基准：大规模 range 分配、cooperative 重分配、offset 提交/读取。

#include <chrono>
#include <cstddef>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {
using Clock = std::chrono::steady_clock;

std::size_t elapsed_us(Clock::time_point start) {
    return static_cast<std::size_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}

std::vector<Partition> partitions(int count) {
    std::vector<Partition> out;
    out.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) out.push_back(i);
    return out;
}

std::vector<std::string> members(int count) {
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) out.push_back("c" + std::to_string(i));
    return out;
}
}  // namespace

void run_bench() {
    const auto ps = partitions(100'000);
    const auto ms = members(200);

    const auto range_start = Clock::now();
    const auto range = assign_range(ms, ps);
    const auto range_us = elapsed_us(range_start);
    std::cout << "== range ==\n"
              << "  100k partitions / 200 members：" << range_us
              << "us；valid=" << validate_assignment(range, ms, ps) << "\n\n";

    const auto coop_start = Clock::now();
    const auto plan = assign_cooperative(range, ms, ps);
    const auto coop_us = elapsed_us(coop_start);
    std::cout << "== cooperative ==\n"
              << "  同规模重分配：" << coop_us << "us；revoked members=" << plan.revoked.size()
              << "\n\n";

    OffsetStore offsets;
    const auto commit_start = Clock::now();
    for (Partition p = 0; p < 20'000; ++p) offsets.commit("g", "c1", 1, {{p, p * 10}});
    const auto commit_us = elapsed_us(commit_start);
    const auto fetch_start = Clock::now();
    std::size_t found = 0;
    for (Partition p = 0; p < 20'000; ++p) {
        if (offsets.fetch("g", p)) ++found;
    }
    const auto fetch_us = elapsed_us(fetch_start);
    std::cout << "== offsets ==\n"
              << "  commit 20k：" << commit_us << "us；fetch 20k：" << fetch_us
              << "us；found=" << found << "\n";
}

}  // namespace archdesign::test
