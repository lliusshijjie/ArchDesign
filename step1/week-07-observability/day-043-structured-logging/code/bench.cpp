// bench.cpp
//
// 基准：5 万条结构化日志（上下文 + 脱敏 + 采样 + JSON 格式化）。

#include <chrono>
#include <cstddef>
#include <iostream>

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
    constexpr int kLogs = 50'000;
    LogContext ctx;
    LogContext::TraceGuard tg(ctx, "4bf92f3577b34da6a3ce929d0e0e4736", "00f067aa0ba902b7");
    SamplerConfig sc{1000, 5, 10, LogLevel::Error};
    StructuredLogger logger("bench", LogLevel::Info, ctx, sc);
    std::size_t bytes = 0;
    logger.set_sink([&](const std::string& line) { bytes += line.size(); });

    const auto t0 = Clock::now();
    for (int i = 0; i < kLogs; ++i) {
        (void)logger.log(LogLevel::Info, "request_ok", {{"latency_ms", std::int64_t{12}}}, i / 100);
    }
    const auto us = elapsed_us(t0);

    std::cout << "== Day 43 Bench ==\n"
              << "  " << kLogs << " logs: " << us << "us (emitted=" << logger.metrics().emitted
              << ", sampled_out=" << logger.metrics().dropped_sampled << ", bytes=" << bytes << ")\n";
}

}  // namespace archdesign::test
