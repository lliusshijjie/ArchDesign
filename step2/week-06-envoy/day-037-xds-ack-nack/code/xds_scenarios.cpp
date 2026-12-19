#include "xds_scenarios.hpp"
#include "xds_client.hpp"
#include "xds_control_plane.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

}  // namespace

int runAckThenNackPreservesLkgScenario()
{
    std::cout << "=== Scenario 1: ack_then_nack_preserves_lkg ===\n";

    XdsControlPlane cp;
    XdsClient client;

    // 1. 下发有效 v1 -> ACK(v1, nonce-1)，数据面路由生效。
    const auto r1 = cp.pushSnapshot("v1", {
        {"/api", "orders_v1"},
        {"/health", "health_v1"}
    });
    const auto ack1 = client.onDiscoveryResponse(r1);
    require(ack1.has_value(), "ACK emitted for v1");
    cp.receiveRequest(*ack1);
    require(ack1->version_info == "v1" && ack1->response_nonce == r1.nonce &&
                ack1->error_detail.empty(),
            "v1 ACKed cleanly");
    require(client.resolveCluster("/api/orders") == "orders_v1", "v1 route active");

    // 2. 下发无效 v2（引用空 cluster）-> NACK(v1, nonce-2, error_detail)，继续保留 v1！
    const auto r2 = cp.pushSnapshot("v2-bad", {
        {"/api", ""}
    });
    const auto nack2 = client.onDiscoveryResponse(r2);
    require(nack2.has_value(), "NACK emitted for v2-bad");
    cp.receiveRequest(*nack2);
    require(nack2->version_info == "v1" && nack2->response_nonce == r2.nonce &&
                !nack2->error_detail.empty(),
            "NACK reports LKG version=v1 with new nonce-2 and error detail");
    require(client.activeVersion() == "v1" &&
                client.resolveCluster("/api/orders") == "orders_v1",
            "data plane keeps LKG v1 routes after invalid update");

    // 3. 再下发另一份重复前缀坏配置 v3 -> 仍 NACK 并维持 v1。
    const auto r3 = cp.pushSnapshot("v3-dup", {
        {"/api", "orders_v3"},
        {"/api", "orders_shadow"}
    });
    const auto nack3 = client.onDiscoveryResponse(r3);
    require(nack3.has_value() && !nack3->error_detail.empty() && nack3->version_info == "v1",
            "duplicate prefix rejected with NACK keeping v1");

    std::cout << "[ack/nack] active=" << client.activeVersion()
              << " acks=" << client.stats().ack_count
              << " nacks=" << client.stats().nack_count
              << " route(/api/orders)=" << client.resolveCluster("/api/orders")
              << " nack_reason=\"" << nack2->error_detail << "\"\n";
    std::cout << "PASS: Scenario 1 verified valid ACK, invalid NACK(LKG version + new nonce), and route retention.\n";
    return 0;
}

int runStaleNonceIgnoredScenario()
{
    std::cout << "=== Scenario 2: stale_nonce_ignored ===\n";

    XdsControlPlane cp;
    XdsClient client;

    const auto r1 = cp.pushSnapshot("v1", {{"/api", "cluster_v1"}});
    const auto r2 = cp.pushSnapshot("v2", {{"/api", "cluster_v2"}});

    // 模拟网络乱序：r2 先到达并生效，过期的 r1 晚到必须被丢弃！
    const auto ack2 = client.onDiscoveryResponse(r2);
    require(ack2.has_value() && ack2->version_info == "v2", "r2 accepted first");
    const auto late_r1 = client.onDiscoveryResponse(r1);
    require(!late_r1.has_value() && client.stats().stale_dropped == 1,
            "stale r1 ignored without rolling back v2");
    require(client.activeVersion() == "v2" && client.resolveCluster("/api/x") == "cluster_v2",
            "v2 remains active");

    std::cout << "[stale nonce] active=" << client.activeVersion()
              << " stale_dropped=" << client.stats().stale_dropped << "\n";
    std::cout << "PASS: Scenario 2 verified out-of-order stale response is discarded.\n";
    return 0;
}

int runRecoveryAfterBadVersionScenario()
{
    std::cout << "=== Scenario 3: recovery_after_bad_version ===\n";

    XdsControlPlane cp;
    XdsClient client;

    // 初始坏配置（没有 LKG）-> NACK 的 version_info 为空字符串。
    const auto r_bad = cp.pushSnapshot("v1-bad", {{"no-leading-slash", "c1"}});
    const auto nack = client.onDiscoveryResponse(r_bad);
    require(nack.has_value() && nack->version_info.empty() && !nack->error_detail.empty(),
            "initial bad config NACKs with empty version_info");

    // 随后控制面修复并发布 v2 -> 正常 ACK 并切到新路由。
    const auto r_good = cp.pushSnapshot("v2-fixed", {{"/orders", "orders_v2"}});
    const auto ack = client.onDiscoveryResponse(r_good);
    require(ack.has_value() && ack->version_info == "v2-fixed" && ack->error_detail.empty(),
            "fixed v2 ACKed after prior NACK");
    require(client.resolveCluster("/orders/1") == "orders_v2", "v2-fixed active");

    std::cout << "[recovery] active=" << client.activeVersion()
              << " acks=" << client.stats().ack_count
              << " nacks=" << client.stats().nack_count << "\n";
    std::cout << "PASS: Scenario 3 verified recovery from initial NACK to fixed config ACK.\n";
    return 0;
}

int runAllScenarios()
{
    if (runAckThenNackPreservesLkgScenario() != 0) {
        return 1;
    }
    if (runStaleNonceIgnoredScenario() != 0) {
        return 1;
    }
    if (runRecoveryAfterBadVersionScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 037 SCENARIOS PASSED\n";
    return 0;
}
