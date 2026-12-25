// demo.cpp
//
// Day 50 配置中心交互式演示。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    ConfigServer server;
    DiskSnapshot disk;
    auto v1 = server.publish("payment", {{"timeout_ms", "200"}, {"rate_limit", "1000"}}, 0);
    std::cout << "[publish] ns=payment v=" << v1.version << " timeout_ms=200\n";

    ConfigClient canary_cli("payment", {"pay-canary-1", {{"env", "canary"}}});
    ConfigClient prod_cli("payment", {"pay-prod-1", {{"env", "prod"}}});
    canary_cli.bootstrap(server, 5, &disk);
    prod_cli.bootstrap(server, 5);

    CanaryRule rule;
    rule.match_labels = {{"env", "canary"}};
    auto v2 = server.publish_canary("payment", {{"timeout_ms", "500"}}, rule, 10);
    canary_cli.sync_from_server(server, 11, &disk);
    prod_cli.sync_from_server(server, 11);
    std::cout << "[canary] v=" << v2.version
              << " canary_cli.timeout_ms=" << canary_cli.get("timeout_ms")
              << " prod_cli.timeout_ms=" << prod_cli.get("timeout_ms") << "\n";

    auto v3 = server.promote_canary("payment", 20);
    prod_cli.sync_from_server(server, 21);
    std::cout << "[promote] v=" << v3.version
              << " prod_cli.timeout_ms=" << prod_cli.get("timeout_ms") << "\n";

    auto v4 = server.rollback("payment", v1.version, 30);
    prod_cli.sync_from_server(server, 31);
    std::cout << "[rollback->v1] new_v=" << v4.version
              << " prod_cli.timeout_ms=" << prod_cli.get("timeout_ms") << "\n";
}

}  // namespace archdesign::test
