// demo.cpp
//
// 演示结构化 JSON 日志、上下文传播、PII 脱敏与突发采样。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    LogContext ctx;
    LogContext::TraceGuard tg(ctx, "4bf92f3577b34da6a3ce929d0e0e4736", "00f067aa0ba902b7");
    LogContext::ScopeGuard sg(ctx, "tenant", std::string("acme"));
    SamplerConfig sc{1000, 2, 10, LogLevel::Error};
    StructuredLogger logger("orders", LogLevel::Info, ctx, sc);

    std::cout << "== 1. 上下文 + 脱敏 + JSON 逃逸 ==\n";
    (void)logger.log(LogLevel::Info, "login alice@acme.io phone 13812345678\nfake",
                     {{"password", std::string("s3cr3t")}}, 100);
    std::cout << "  " << logger.lines().front() << "\n\n";

    std::cout << "== 2. 突发采样（INFO 限流，ERROR 永不丢弃） ==\n";
    for (int i = 0; i < 10; ++i) (void)logger.log(LogLevel::Info, "heartbeat", {}, 100 + i);
    for (int i = 0; i < 3; ++i) (void)logger.log(LogLevel::Error, "db_down", {}, 100 + i);
    const auto& m = logger.metrics();
    std::cout << "  emitted=" << m.emitted << ", dropped_sampled=" << m.dropped_sampled
              << ", redactions=" << m.redactions << "\n";
}

}  // namespace archdesign::test
