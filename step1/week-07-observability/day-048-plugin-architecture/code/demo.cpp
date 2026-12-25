// demo.cpp
//
// 演示 SPI 注册、过滤器洋葱顺序、短路与能力沙箱/故障隔离。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    FilterChain chain;
    chain.add({"hdr", {1, 0}, 10, CapAll, false, 100},
              std::make_unique<HeaderRewriteFilter>("X-Edge", "gw1", "X-Resp", "ok"));
    chain.add({"auth", {1, 0}, 20, CapReadHeaders | CapShortCircuit, true, 100},
              std::make_unique<AuthFilter>("Bearer token"));
    chain.add({"cache", {1, 0}, 30, CapAll, false, 100}, std::make_unique<ResponseCacheFilter>());

    int hits = 0;
    auto backend = [&](const HttpRequest&) {
        ++hits;
        return HttpResponse{200, {}, "hello"};
    };

    const HttpResponse unauth = chain.execute({"/api", {}, ""}, backend);
    const HttpResponse miss = chain.execute({"/api", {{"Authorization", "Bearer token"}}, ""}, backend);
    const HttpResponse hit = chain.execute({"/api", {{"Authorization", "Bearer token"}}, ""}, backend);

    std::cout << "== Day 48 Plugin Chain Demo ==\n"
              << "  unauth -> status=" << unauth.status << ", resp_hdr=" << unauth.headers.at("X-Resp") << "\n"
              << "  miss   -> status=" << miss.status << ", cache=" << miss.headers.at("X-Cache") << "\n"
              << "  hit    -> status=" << hit.status << ", cache=" << hit.headers.at("X-Cache")
              << ", backend_calls=" << hits << "\n";
}

}  // namespace archdesign::test
