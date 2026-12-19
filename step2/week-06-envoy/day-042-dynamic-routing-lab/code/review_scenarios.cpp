#include "review_scenarios.hpp"
#include "dynamic_proxy.hpp"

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

void bootstrapProxy(DynamicProxy& proxy)
{
    proxy.pushEdsUpdate(LabEdsUpdate{"eds_v1", "e1", {{"a1", 1}, {"a2", 1}}});
    const LabAck ack = proxy.pushXdsBundle(LabXdsBundle{
        "v1", "n1", 1,
        {{"/api", "orders_v1"}},
        {{"orders_v1", "eds_v1"}}
    });
    require(!ack.is_nack && !ack.warming && ack.reported_version == "v1", "v1 bootstrapped");
}

}  // namespace

int runValidUpdateAndWarmingScenario()
{
    std::cout << "=== Scenario 1: valid_update_and_warming ===\n";

    DynamicProxy proxy;
    bootstrapProxy(proxy);

    // 推送引用 eds_v2 的 v2 配置，但 eds_v2 尚未到达 -> 进入 warming，线上流量仍留在 v1。
    const LabAck w = proxy.pushXdsBundle(LabXdsBundle{
        "v2", "n2", 2,
        {{"/api", "orders_v2"}},
        {{"orders_v2", "eds_v2"}}
    });
    require(w.warming && w.reported_version == "v1" && proxy.hasWarmingBundle(), "v2 warming");

    const auto d_before = proxy.handleRequest("/api/orders");
    require(d_before.http_status == 200 && d_before.cluster_name == "orders_v1" &&
                d_before.active_version == "v1",
            "traffic stays on v1 while v2 warms");
    proxy.finishRequest(d_before, 200, 10);

    // eds_v2 到达 -> 自动原子提升 v2 接管新请求。
    require(proxy.pushEdsUpdate(LabEdsUpdate{"eds_v2", "e2", {{"b1", 1}}}), "eds_v2 promoted v2");
    require(!proxy.hasWarmingBundle() && proxy.activeVersion() == "v2", "v2 active");

    const auto d_after = proxy.handleRequest("/api/orders");
    require(d_after.http_status == 200 && d_after.cluster_name == "orders_v2" &&
                d_after.endpoint_id == "b1",
            "new traffic hits v2@b1");
    proxy.finishRequest(d_after, 200, 20);

    std::cout << "[warming] before_eds=orders_v1 -> after_eds=orders_v2@b1\n";
    std::cout << "PASS: Scenario 1 verified atomic warming promotion on EDS arrival.\n";
    return 0;
}

int runBadConfigNackIsolationScenario()
{
    std::cout << "=== Scenario 2: bad_config_nack_isolation ===\n";

    DynamicProxy proxy;
    bootstrapProxy(proxy);

    // 推送坏配置（路由引用不存在的 cluster）-> NACK 并保留 LKG v1。
    const LabAck nack = proxy.pushXdsBundle(LabXdsBundle{
        "v2-broken", "n2", 2,
        {{"/api", "nonexistent_cluster"}},
        {{"orders_v1", "eds_v1"}}
    });
    require(nack.is_nack && nack.reported_version == "v1" && nack.response_nonce == "n2",
            "bad bundle NACKed with LKG version v1");

    const auto d = proxy.handleRequest("/api/orders");
    require(d.http_status == 200 && d.cluster_name == "orders_v1", "v1 keeps serving cleanly");
    proxy.finishRequest(d, 200, 10);

    // 推送乱序旧包 sequence=1 -> 被忽略，不产生 NACK 或回滚。
    const LabAck stale = proxy.pushXdsBundle(LabXdsBundle{
        "v0-stale", "n0", 1,
        {{"/api", "orders_v1"}},
        {{"orders_v1", "eds_v1"}}
    });
    require(stale.stale_ignored && proxy.activeVersion() == "v1", "stale bundle ignored");

    std::cout << "[isolation] nack_ver=" << nack.reported_version
              << " nacks=" << proxy.nackCount()
              << " active=" << proxy.activeVersion() << "\n";
    std::cout << "PASS: Scenario 2 verified NACK preserves LKG routes and stale updates are ignored.\n";
    return 0;
}

int runEndpointDrainAndOutlierScenario()
{
    std::cout << "=== Scenario 3: endpoint_drain_and_outlier ===\n";

    DynamicProxy proxy;
    bootstrapProxy(proxy);

    // 1. 优雅排空：在 a1 有一条在途请求时移除 a1，新请求只落到 a2/a3，在途完成后 a1 物理移除。
    const auto r1 = proxy.handleRequest("/api/1");
    require(r1.http_status == 200 && r1.endpoint_id == "a1", "first request on a1");

    proxy.pushEdsUpdate(LabEdsUpdate{"eds_v1", "e2", {{"a2", 1}, {"a3", 1}}});
    require(proxy.isEndpointDraining("eds_v1", "a1"), "a1 draining while r1 in flight");
    for (int i = 0; i < 4; ++i) {
        const auto d = proxy.handleRequest("/api/x");
        require(d.http_status == 200 && d.endpoint_id != "a1", "new requests bypass draining a1");
        proxy.finishRequest(d, 200, 10);
    }
    proxy.finishRequest(r1, 200, 20);
    require(!proxy.hasEndpoint("eds_v1", "a1"), "a1 removed after r1 finished");

    // 2. 异常摘除：向 a2 连续返回两次 503 -> 摘除 100ms（50% 上限内），所有流量自动切向健康的 a3；到期恢复。
    for (int i = 0; i < 2; ++i) {
        const auto d = proxy.handleRequest("/api/fail");
        if (d.endpoint_id != "a2") {
            proxy.finishRequest(d, 200, 30);
            const auto d2 = proxy.handleRequest("/api/fail");
            require(d2.endpoint_id == "a2", "round-robin hits a2");
            proxy.finishRequest(d2, 503, 35 + i * 5);
        } else {
            proxy.finishRequest(d, 503, 35 + i * 5);
        }
    }
    require(proxy.isEndpointEjected("a2"), "a2 ejected after 2 consecutive 503s");

    for (int i = 0; i < 4; ++i) {
        const auto d = proxy.handleRequest("/api/healthy");
        require(d.http_status == 200 && d.endpoint_id == "a3", "all traffic shifts to healthy a3");
        proxy.finishRequest(d, 200, 50);
    }
    require(proxy.tick(200) == 1 && !proxy.isEndpointEjected("a2"), "a2 recovered after window");

    std::cout << "[drain+outlier] a1_drained=1 a2_ejected_then_recovered=1 a3_served=4\n";
    std::cout << "PASS: Scenario 3 verified endpoint graceful drain and outlier ejection/recovery.\n";
    return 0;
}

int runOverloadShedAndRecoveryScenario()
{
    std::cout << "=== Scenario 4: overload_shed_and_recovery ===\n";

    DynamicProxy proxy;
    bootstrapProxy(proxy);

    // 1. 0.78 轻度过载：放行但关 keep-alive。
    proxy.setMemoryPressure(0.78);
    const auto d_light = proxy.handleRequest("/api/orders", true);
    require(d_light.http_status == 200 && !d_light.keep_alive, "keep-alive disabled at 0.78");
    proxy.finishRequest(d_light, 200, 10);

    // 2. 0.94 重度过载：业务 503 拒绝，/healthz 探针仍放行。
    proxy.setMemoryPressure(0.94);
    const auto d_shed = proxy.handleRequest("/api/orders", true);
    const auto d_health = proxy.handleRequest("/healthz", true);
    require(d_shed.http_status == 503 && d_health.http_status == 200 &&
                proxy.overloadRejected503() == 1,
            "business shed 503 while /healthz bypasses");

    // 3. 0.85 迟滞区间：仍保持 503 拒绝。
    proxy.setMemoryPressure(0.85);
    require(proxy.handleRequest("/api/orders", true).http_status == 503,
            "hysteresis holds rejection at 0.85");

    // 4. 0.60 恢复正常：重新放行并允许 keep-alive。
    proxy.setMemoryPressure(0.60);
    const auto d_ok = proxy.handleRequest("/api/orders", true);
    require(d_ok.http_status == 200 && d_ok.keep_alive, "fully recovered at 0.60");
    proxy.finishRequest(d_ok, 200, 30);

    std::cout << "[overload] rejected_503=" << proxy.overloadRejected503()
              << " recovered_status=" << d_ok.http_status << "(ka=" << (d_ok.keep_alive ? 1 : 0) << ")\n";
    std::cout << "PASS: Scenario 4 verified overload shedding, health bypass, hysteresis, and recovery.\n";
    return 0;
}

int runAllScenarios()
{
    if (runValidUpdateAndWarmingScenario() != 0) {
        return 1;
    }
    if (runBadConfigNackIsolationScenario() != 0) {
        return 1;
    }
    if (runEndpointDrainAndOutlierScenario() != 0) {
        return 1;
    }
    if (runOverloadShedAndRecoveryScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 042 SCENARIOS PASSED\n";
    return 0;
}
