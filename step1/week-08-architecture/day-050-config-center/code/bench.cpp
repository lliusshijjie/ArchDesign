// bench.cpp
//
// Day 50 灰度规则匹配与配置查询基准。

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_bench() {
    ConfigServer server;
    server.publish("checkout", {{"timeout_ms", "200"}, {"retry", "2"}}, 0);
    CanaryRule rule;
    rule.percentage = 15;
    server.publish_canary("checkout", {{"timeout_ms", "350"}}, rule, 1);

    std::vector<ClientIdentity> clients;
    clients.reserve(64);
    for (int i = 0; i < 64; ++i) {
        clients.push_back({"svc-" + std::to_string(i), {{"zone", (i % 2 == 0) ? "a" : "b"}}});
    }

    constexpr int kOps = 50000;
    const auto start = std::chrono::steady_clock::now();
    std::size_t hits = 0;
    for (int i = 0; i < kOps; ++i) {
        auto res = server.pull("checkout", clients[static_cast<std::size_t>(i & 63)], i);
        if (res.snapshot.has_value() && res.snapshot->is_canary) {
            ++hits;
        }
    }
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[bench] day-050 config lookups: " << kOps << " ops in " << elapsed_ms
              << " ms (canary_hits=" << hits << ")\n";
}

}  // namespace archdesign::test
