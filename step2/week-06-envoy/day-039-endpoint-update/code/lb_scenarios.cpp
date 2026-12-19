#include "lb_scenarios.hpp"
#include "endpoint_manager.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

}  // namespace

int runRemoveEndpointDrainScenario()
{
    std::cout << "=== Scenario 1: remove_endpoint_drain ===\n";

    EndpointManager mgr(LbPolicy::kWeightedRoundRobin);
    mgr.applyEdsSnapshot({
        {"ep-1", 1, true},
        {"ep-2", 1, true}
    });

    // 发起 2 条在途请求，分别落到 ep-1 和 ep-2。
    const RequestHandle r1 = mgr.startRequest();
    const RequestHandle r2 = mgr.startRequest();
    require(r1.ok && r2.ok && r1.endpoint_id != r2.endpoint_id, "one in-flight request per endpoint");

    // EDS 移除 ep-1（仅保留 ep-2 和新增 ep-3）-> ep-1 进入 draining，不强断 r1！
    mgr.applyEdsSnapshot({
        {"ep-2", 1, true},
        {"ep-3", 1, true}
    });
    require(mgr.hasEndpoint("ep-1") && mgr.findEndpoint("ep-1")->draining &&
                mgr.drainingEndpointCount() == 1,
            "ep-1 kept in draining state while r1 is still in flight");

    // 后续 6 条新请求绝不会再被分配到 ep-1。
    for (int i = 0; i < 6; ++i) {
        const RequestHandle h = mgr.startRequest();
        require(h.ok && h.endpoint_id != "ep-1", "new requests bypass draining ep-1");
    }

    // 原本在 ep-1 上的在途请求 r1 正常完成后，ep-1 立即被物理摘除！
    const uint64_t on_ep1 = (r1.endpoint_id == "ep-1") ? r1.request_id : r2.request_id;
    require(mgr.completeRequest(on_ep1), "in-flight request on ep-1 completes cleanly");
    require(!mgr.hasEndpoint("ep-1") && mgr.drainingEndpointCount() == 0,
            "drained ep-1 removed once active_requests reaches 0");

    std::cout << "[drain] draining_after_eds=1 new_reqs_to_ep1=0 ep1_exists_after_finish="
              << (mgr.hasEndpoint("ep-1") ? 1 : 0) << "\n";
    std::cout << "PASS: Scenario 1 verified new traffic switches away while in-flight request drains cleanly.\n";
    return 0;
}

int runWeightedRoundRobinScenario()
{
    std::cout << "=== Scenario 2: weighted_round_robin ===\n";

    EndpointManager mgr(LbPolicy::kWeightedRoundRobin);
    mgr.applyEdsSnapshot({
        {"ep-heavy", 3, true},
        {"ep-light", 1, true}
    });

    for (int i = 0; i < 8; ++i) {
        const RequestHandle h = mgr.startRequest();
        require(h.ok, "request assigned");
        mgr.completeRequest(h.request_id);
    }
    const uint64_t heavy = mgr.findEndpoint("ep-heavy")->total_assigned;
    const uint64_t light = mgr.findEndpoint("ep-light")->total_assigned;
    require(heavy == 6 && light == 2, "3:1 weight distribution verified (6 vs 2)");

    std::cout << "[wrr] ep-heavy(w=3)=" << heavy << " ep-light(w=1)=" << light << "\n";
    std::cout << "PASS: Scenario 2 verified weighted round-robin proportions.\n";
    return 0;
}

int runLeastRequestSkewScenario()
{
    std::cout << "=== Scenario 3: least_request_skew ===\n";

    EndpointManager mgr(LbPolicy::kLeastRequest);
    mgr.applyEdsSnapshot({
        {"ep-slow", 1, true},
        {"ep-fast", 1, true}
    });

    // 模拟 ep-slow 一直卡住第 1 条请求未完成，其余 5 条请求应全部被 Least Request 导向空闲的 ep-fast！
    const RequestHandle first = mgr.startRequest();
    require(first.ok, "first request");
    const std::string slow_id = first.endpoint_id;
    const std::string fast_id = (slow_id == "ep-slow") ? "ep-fast" : "ep-slow";

    for (int i = 0; i < 5; ++i) {
        const RequestHandle h = mgr.startRequest();
        require(h.ok && h.endpoint_id == fast_id, "least request routes around busy slow endpoint");
        mgr.completeRequest(h.request_id);
    }

    require(mgr.findEndpoint(slow_id)->active_requests == 1 &&
                mgr.findEndpoint(fast_id)->total_completed == 5,
            "fast endpoint absorbed all 5 subsequent requests while slow stayed busy");

    std::cout << "[least-request] busy=" << slow_id << "(active=1) fast="
              << fast_id << "(completed=5)\n";
    std::cout << "PASS: Scenario 3 verified Least Request avoids stalled backend.\n";
    return 0;
}

int runAllScenarios()
{
    if (runRemoveEndpointDrainScenario() != 0) {
        return 1;
    }
    if (runWeightedRoundRobinScenario() != 0) {
        return 1;
    }
    if (runLeastRequestSkewScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 039 SCENARIOS PASSED\n";
    return 0;
}
