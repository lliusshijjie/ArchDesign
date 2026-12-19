#include "overload_scenarios.hpp"
#include "data_plane_guard.hpp"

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

OverloadManager makeDefaultManager()
{
    OverloadManager mgr;
    mgr.addTrigger(ActionTriggerConfig{OverloadAction::kDisableKeepalive, 0.75, 0.65});
    mgr.addTrigger(ActionTriggerConfig{OverloadAction::kStopAcceptingRequests, 0.90, 0.80});
    return mgr;
}

}  // namespace

int runGraduatedSheddingScenario()
{
    std::cout << "=== Scenario 1: graduated_shedding ===\n";

    OverloadManager mgr = makeDefaultManager();
    DataPlaneGuard guard(mgr);

    // 1. 正常压力 0.50 -> 放行且保持 keep-alive。
    mgr.updatePressure(0.50);
    const auto d1 = guard.admitRequest("/api/orders", true);
    require(d1.allowed && d1.http_status == 200 && d1.keep_alive, "normal pressure allows keep-alive");

    // 2. 轻度过载 0.78 -> 放行业务请求，但关闭 keep-alive 尽快释放连接内存。
    mgr.updatePressure(0.78);
    const auto d2 = guard.admitRequest("/api/orders", true);
    require(d2.allowed && d2.http_status == 200 && !d2.keep_alive &&
                d2.reason == "overload_disable_keepalive",
            "0.78 pressure disables keep-alive while still serving");

    // 3. 重度过载 0.93 -> 入口直接 503 拒接新请求。
    mgr.updatePressure(0.93);
    const auto d3 = guard.admitRequest("/api/orders", true);
    require(!d3.allowed && d3.http_status == 503 && d3.reason == "overload_stop_accepting_requests",
            "0.93 pressure sheds new requests with 503");

    std::cout << "[tiers] p=0.50->200(ka=1) p=0.78->200(ka=0) p=0.93->503(" << d3.reason << ")\n";
    std::cout << "PASS: Scenario 1 verified graduated overload shedding.\n";
    return 0;
}

int runHysteresisRecoveryScenario()
{
    std::cout << "=== Scenario 2: hysteresis_recovery ===\n";

    OverloadManager mgr = makeDefaultManager();
    DataPlaneGuard guard(mgr);

    // 升到 0.92 触发全部动作。
    mgr.updatePressure(0.92);
    require(mgr.isActionActive(OverloadAction::kStopAcceptingRequests) &&
                mgr.isActionActive(OverloadAction::kDisableKeepalive),
            "both overload actions active at 0.92");

    // 回落到 0.85（高于恢复阈值 0.80）-> 保持拒绝，防止边界震荡抖动！
    mgr.updatePressure(0.85);
    require(mgr.isActionActive(OverloadAction::kStopAcceptingRequests),
            "hysteresis keeps reject active at 0.85 > 0.80");

    // 回落到 0.78（<= 0.80）-> 解除 503 拒接，但 keep-alive 仍关闭（0.78 > 0.65）。
    mgr.updatePressure(0.78);
    require(!mgr.isActionActive(OverloadAction::kStopAcceptingRequests) &&
                mgr.isActionActive(OverloadAction::kDisableKeepalive),
            "503 cleared at 0.78 while disable-keepalive remains active");

    // 再回落到 0.60（<= 0.65）-> 完全恢复正常。
    mgr.updatePressure(0.60);
    const auto d = guard.admitRequest("/api/orders", true);
    require(d.allowed && d.keep_alive &&
                !mgr.isActionActive(OverloadAction::kDisableKeepalive),
            "fully recovered at 0.60");

    std::cout << "[hysteresis] 0.92(stop) -> 0.85(hold stop) -> 0.78(ka=0) -> 0.60(normal)\n";
    std::cout << "PASS: Scenario 2 verified hysteresis prevents threshold flapping.\n";
    return 0;
}

int runHealthBypassAndMetricsScenario()
{
    std::cout << "=== Scenario 3: health_bypass_and_metrics ===\n";

    OverloadManager mgr = makeDefaultManager();
    DataPlaneGuard guard(mgr);

    mgr.updatePressure(0.95);
    const auto h = guard.admitRequest("/healthz", true);
    const auto b1 = guard.admitRequest("/api/a", true);
    const auto b2 = guard.admitRequest("/api/b", true);

    require(h.allowed && h.http_status == 200 && h.reason == "health_bypass",
            "/healthz bypasses overload rejection");
    require(!b1.allowed && !b2.allowed && b1.http_status == 503,
            "business requests shed with 503");

    const OverloadMetrics& m = guard.metrics();
    require(m.total_requests == 3 && m.allowed_requests == 1 &&
                m.health_bypass_allowed == 1 && m.rejected_503_overload == 2,
            "metrics accurately reflect bypass and 503 counts");

    std::cout << "[metrics] total=" << m.total_requests
              << " rejected_503=" << m.rejected_503_overload
              << " health_bypass=" << m.health_bypass_allowed << "\n";
    std::cout << "PASS: Scenario 3 verified health-check bypass and overload metrics.\n";
    return 0;
}

int runAllScenarios()
{
    if (runGraduatedSheddingScenario() != 0) {
        return 1;
    }
    if (runHysteresisRecoveryScenario() != 0) {
        return 1;
    }
    if (runHealthBypassAndMetricsScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 041 SCENARIOS PASSED\n";
    return 0;
}
