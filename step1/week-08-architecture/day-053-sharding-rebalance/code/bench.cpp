// bench.cpp
//
// Day 53 一致性哈希环查找吞吐基准。

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_bench() {
    ConsistentHashRing ring(128);
    for (int i = 0; i < 16; ++i) {
        ring.add_node("shard-" + std::to_string(i));
    }

    std::vector<std::string> keys;
    keys.reserve(1024);
    for (int i = 0; i < 1024; ++i) {
        keys.push_back("order:" + std::to_string(i));
    }

    constexpr int kOps = 200000;
    const auto start = std::chrono::steady_clock::now();
    std::size_t acc = 0;
    for (int i = 0; i < kOps; ++i) {
        acc += ring.locate(keys[static_cast<std::size_t>(i & 1023)]).size();
    }
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[bench] day-053 ring lookup: " << kOps << " ops in " << elapsed_ms
              << " ms (checksum=" << acc << ")\n";
}

}  // namespace archdesign::test
