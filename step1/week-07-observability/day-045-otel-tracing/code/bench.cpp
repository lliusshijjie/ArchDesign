// bench.cpp
//
// 基准：5 万次 span 创建 + W3C roundtrip。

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
    constexpr int kSpans = 50'000;
    Tracer tracer("bench");
    Headers h;
    int parsed = 0;

    const auto t0 = Clock::now();
    for (int i = 0; i < kSpans; ++i) {
        Span s = tracer.start_root_span("op", i);
        inject_context(h, s.context());
        if (extract_context(h).has_value()) ++parsed;
        tracer.end_span(s, i + 1);
    }
    const auto us = elapsed_us(t0);

    std::cout << "== Day 45 Bench ==\n"
              << "  " << kSpans << " spans + W3C roundtrip: " << us << "us (parsed=" << parsed
              << ")\n";
}

}  // namespace archdesign::test
