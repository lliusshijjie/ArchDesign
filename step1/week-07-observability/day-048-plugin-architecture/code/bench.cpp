// bench.cpp
//
// 基准：5 万次经过 3 层过滤器的请求。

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
    constexpr int kReqs = 50'000;
    FilterChain chain;
    chain.add({"h1", {1, 0}, 10, CapAll, false, 100},
              std::make_unique<HeaderRewriteFilter>("X-1", "a", "X-R1", "b"));
    chain.add({"auth", {1, 0}, 20, CapReadHeaders | CapShortCircuit, true, 100},
              std::make_unique<AuthFilter>("ok"));
    chain.add({"meta", {1, 0}, 30, CapAll, false, 100},
              std::make_unique<MetadataInterceptorFilter>("m", "1", "X-M"));

    HttpRequest req{"/bench", {{"Authorization", "ok"}}, ""};
    auto backend = [](const HttpRequest&) { return HttpResponse{200, {}, "ok"}; };

    const auto t0 = Clock::now();
    int ok = 0;
    for (int i = 0; i < kReqs; ++i) {
        if (chain.execute(req, backend).status == 200) ++ok;
    }
    const auto us = elapsed_us(t0);

    std::cout << "== Day 48 Bench ==\n"
              << "  " << kReqs << " filtered requests: " << us << "us (ok=" << ok << ")\n";
}

}  // namespace archdesign::test
