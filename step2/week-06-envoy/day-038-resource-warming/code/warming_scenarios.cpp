#include "warming_scenarios.hpp"
#include "warming_manager.hpp"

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

void bootstrapV1(WarmingManager& wm)
{
    wm.onEndpointsUpdate(WarmingEndpoints{"eds_v1", "v1", {"10.0.0.1:8080"}});
    wm.onClusterUpdate(WarmingCluster{"orders", "v1", "eds_v1", 0}, 0);
    wm.onRouteConfigUpdate(WarmingRouteConfig{"rds_v1", "v1", "orders"});
    wm.onListenerUpdate(WarmingListener{"http_in", "v1", "rds_v1", 0}, 0);
}

}  // namespace

int runListenerWarmingWaitsRdsScenario()
{
    std::cout << "=== Scenario 1: listener_warming_waits_rds ===\n";

    WarmingManager wm(100);
    bootstrapV1(wm);
    require(wm.activeListenerVersion("http_in") == "v1", "v1 listener active");
    require(wm.routeTraffic("http_in") == "v1@10.0.0.1:8080", "v1 serving traffic");

    // 推送引用 rds_v2 的新 Listener v2，但 rds_v2 尚未到达 -> 停在 warming，active 仍是 v1！
    wm.onListenerUpdate(WarmingListener{"http_in", "v2", "rds_v2", 0}, 20);
    require(wm.listenerWarmingPhase("http_in") == ResourcePhase::kWarming, "v2 listener is warming");
    require(wm.activeListenerVersion("http_in") == "v1", "active stays v1 while v2 warms");
    require(wm.routeTraffic("http_in") == "v1@10.0.0.1:8080", "traffic uninterrupted on v1");

    // rds_v2 延迟到达 -> warming 中的 v2 原子提升为 active！
    wm.onRouteConfigUpdate(WarmingRouteConfig{"rds_v2", "v2", "orders"});
    require(wm.warmingListenerCount() == 0 && wm.activeListenerVersion("http_in") == "v2",
            "v2 listener promoted atomically once rds_v2 arrived");

    std::cout << "[LDS warming] before_rds=v1(warming=1) -> after_rds=v2(warming=0)\n";
    std::cout << "PASS: Scenario 1 verified Listener warming waits for RDS dependency.\n";
    return 0;
}

int runClusterWarmingWaitsEdsScenario()
{
    std::cout << "=== Scenario 2: cluster_warming_waits_eds ===\n";

    WarmingManager wm(100);
    bootstrapV1(wm);

    // 推送依赖 eds_v2 的 Cluster v2，在 eds_v2 到达前，流量继续打向已激活的 v1@10.0.0.1:8080。
    wm.onClusterUpdate(WarmingCluster{"orders", "v2", "eds_v2", 0}, 10);
    require(wm.clusterWarmingPhase("orders") == ResourcePhase::kWarming, "cluster v2 warming");
    require(wm.activeClusterVersion("orders") == "v1", "active cluster remains v1");
    require(wm.routeTraffic("http_in") == "v1@10.0.0.1:8080", "requests stay on v1");

    // eds_v2 到达 -> Cluster v2 瞬间激活并接管全部流量。
    wm.onEndpointsUpdate(WarmingEndpoints{"eds_v2", "v2", {"10.0.0.2:8080"}});
    require(wm.warmingClusterCount() == 0 && wm.activeClusterVersion("orders") == "v2",
            "cluster v2 promoted after eds_v2 arrival");
    require(wm.routeTraffic("http_in") == "v2@10.0.0.2:8080", "traffic switched atomically to v2");

    std::cout << "[CDS warming] before_eds=v1@10.0.0.1:8080 -> after_eds=" << wm.routeTraffic("http_in") << "\n";
    std::cout << "PASS: Scenario 2 verified Cluster warming waits for EDS endpoints.\n";
    return 0;
}

int runWarmingTimeoutKeepsActiveScenario()
{
    std::cout << "=== Scenario 3: warming_timeout_keeps_active ===\n";

    WarmingManager wm(100);
    bootstrapV1(wm);

    // 控制面漏发了 eds_missing，Cluster v2 在 t=10 进入 warming（超时点 t=110）。
    wm.onClusterUpdate(WarmingCluster{"orders", "v2-stuck", "eds_missing", 0}, 10);
    require(wm.warmingClusterCount() == 1, "v2-stuck warming");
    require(wm.tickTimeouts(100) == 0 && wm.warmingClusterCount() == 1, "not expired at t=100");

    // 到达 t=115 超时 -> 清理 warming 条目，记录 timeout，旧 active v1 毫无中断！
    require(wm.tickTimeouts(115) == 1 && wm.warmingClusterCount() == 0 &&
                wm.stats().warming_timeouts == 1,
            "warming entry evicted on timeout");
    require(wm.activeClusterVersion("orders") == "v1" &&
                wm.routeTraffic("http_in") == "v1@10.0.0.1:8080",
            "existing active v1 keeps serving traffic after warming timeout");

    std::cout << "[timeout] expired=" << wm.stats().warming_timeouts
              << " active=" << wm.activeClusterVersion("orders")
              << " route=" << wm.routeTraffic("http_in") << "\n";
    std::cout << "PASS: Scenario 3 verified warming timeout eviction preserves active configuration.\n";
    return 0;
}

int runAllScenarios()
{
    if (runListenerWarmingWaitsRdsScenario() != 0) {
        return 1;
    }
    if (runClusterWarmingWaitsEdsScenario() != 0) {
        return 1;
    }
    if (runWarmingTimeoutKeepsActiveScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 038 SCENARIOS PASSED\n";
    return 0;
}
