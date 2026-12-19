#include "model_scenarios.hpp"
#include "request_router.hpp"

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

ResourceRegistry buildBaseRegistry()
{
    ResourceRegistry reg;
    reg.upsertListener(ListenerResource{"http_ingress", "0.0.0.0", 8080, "edge_routes"});
    reg.upsertRouteConfig(RouteConfigResource{
        "edge_routes",
        {
            VirtualHost{
                "orders_vh",
                {"orders.example.com"},
                {
                    {RouteMatchType::kExact, "/api/orders/health", "health_cluster", ""},
                    {RouteMatchType::kPrefix, "/api/orders", "orders_cluster", "/v1/orders"},
                    {RouteMatchType::kPrefix, "/", "default_cluster", ""}
                }
            },
            VirtualHost{
                "wildcard_vh",
                {"*.example.com"},
                {
                    {RouteMatchType::kPrefix, "/", "wildcard_cluster", ""}
                }
            },
            VirtualHost{
                "fallback_vh",
                {"*"},
                {
                    {RouteMatchType::kPrefix, "/", "default_cluster", ""}
                }
            }
        }
    });
    reg.upsertCluster(ClusterResource{"orders_cluster", "orders_eds"});
    reg.upsertCluster(ClusterResource{"health_cluster", "health_eds"});
    reg.upsertCluster(ClusterResource{"wildcard_cluster", "wildcard_eds"});
    reg.upsertCluster(ClusterResource{"default_cluster", "default_eds"});

    reg.upsertEndpoints(ClusterLoadAssignment{
        "orders_eds",
        {
            {"ord-1", "10.0.1.11", 9000, 2, true},
            {"ord-2", "10.0.1.12", 9000, 1, true}
        }
    });
    reg.upsertEndpoints(ClusterLoadAssignment{
        "health_eds",
        {{"hc-1", "10.0.1.99", 9000, 1, true}}
    });
    reg.upsertEndpoints(ClusterLoadAssignment{
        "wildcard_eds",
        {{"wc-1", "10.0.2.10", 9000, 1, true}}
    });
    reg.upsertEndpoints(ClusterLoadAssignment{
        "default_eds",
        {{"def-1", "10.0.3.10", 9000, 1, true}}
    });
    return reg;
}

}  // namespace

int runFullChainTraceScenario()
{
    std::cout << "=== Scenario 1: full_chain_trace ===\n";

    ResourceRegistry reg = buildBaseRegistry();
    RequestRouter router(reg);

    int ord1_hits = 0;
    int ord2_hits = 0;
    ForwardDecision sample;
    for (int i = 0; i < 6; ++i) {
        const ForwardDecision d = router.route(HttpRequest{
            "127.0.0.1", 8080, "orders.example.com", "/api/orders/42"});
        require(d.http_status == 200 && d.upstream_path == "/v1/orders/42",
                "routed 200 with prefix rewrite");
        require(d.listener_name == "http_ingress" && d.route_config_name == "edge_routes" &&
                    d.virtual_host_name == "orders_vh" && d.matched_cluster == "orders_cluster",
                "all four resource layers resolved");
        if (d.selected_endpoint_id == "ord-1") {
            ++ord1_hits;
        } else if (d.selected_endpoint_id == "ord-2") {
            ++ord2_hits;
        }
        sample = d;
    }
    require(ord1_hits == 4 && ord2_hits == 2, "2:1 weighted endpoint distribution verified");

    std::cout << "[trace]";
    for (const auto& step : sample.trace) {
        std::cout << " -> " << step;
    }
    std::cout << " (rewrite=" << sample.upstream_path << ")\n";
    std::cout << "[weights] ord-1=" << ord1_hits << " ord-2=" << ord2_hits << "\n";
    std::cout << "PASS: Scenario 1 verified LDS -> RDS -> CDS -> EDS full chain.\n";
    return 0;
}

int runVhostAndPrefixMatchScenario()
{
    std::cout << "=== Scenario 2: vhost_and_prefix_match ===\n";

    ResourceRegistry reg = buildBaseRegistry();
    RequestRouter router(reg);

    // 1. 精确路径匹配优先于前缀匹配。
    const auto exact = router.route(HttpRequest{"127.0.0.1", 8080, "orders.example.com", "/api/orders/health"});
    require(exact.http_status == 200 && exact.matched_cluster == "health_cluster",
            "exact route wins over /api/orders prefix");

    // 2. 通配符域名优先于 "*" 兜底，但弱于精确域名。
    const auto wc = router.route(HttpRequest{"127.0.0.1", 8080, "shop.example.com", "/items"});
    require(wc.http_status == 200 && wc.virtual_host_name == "wildcard_vh" &&
                wc.matched_cluster == "wildcard_cluster",
            "*.example.com matches shop.example.com");

    const auto fb = router.route(HttpRequest{"127.0.0.1", 8080, "other.org", "/"});
    require(fb.http_status == 200 && fb.virtual_host_name == "fallback_vh",
            "wildcard '*' catches other domains");

    std::cout << "[match] exact=" << exact.matched_cluster
              << " wildcard_vhost=" << wc.virtual_host_name
              << " fallback_vhost=" << fb.virtual_host_name << "\n";
    std::cout << "PASS: Scenario 2 verified virtual host specificity and route precedence.\n";
    return 0;
}

int runMissingResourceAndUnhealthyScenario()
{
    std::cout << "=== Scenario 3: missing_resource_and_unhealthy ===\n";

    ResourceRegistry reg = buildBaseRegistry();
    RequestRouter router(reg);

    // 1. 端口未监听 -> 404 listener_not_found。
    const auto no_l = router.route(HttpRequest{"127.0.0.1", 9999, "orders.example.com", "/"});
    require(no_l.http_status == 404 && no_l.error_detail == "listener_not_found", "missing listener");

    // 2. Cluster 存在但全部 Endpoint 不健康 -> 503 no_healthy_upstream。
    reg.upsertEndpoints(ClusterLoadAssignment{
        "orders_eds",
        {{"ord-1", "10.0.1.11", 9000, 1, false}}
    });
    const auto no_ep = router.route(HttpRequest{"127.0.0.1", 8080, "orders.example.com", "/api/orders/1"});
    require(no_ep.http_status == 503 && no_ep.error_detail == "no_healthy_upstream",
            "all unhealthy endpoints return 503");

    // 3. 路由引用不存在的 Cluster -> 503 cluster_not_found。
    reg.upsertRouteConfig(RouteConfigResource{
        "edge_routes",
        {VirtualHost{"only", {"*"}, {{RouteMatchType::kPrefix, "/", "ghost_cluster", ""}}}}
    });
    const auto no_c = router.route(HttpRequest{"127.0.0.1", 8080, "any", "/"});
    require(no_c.http_status == 503 && no_c.error_detail == "cluster_not_found", "missing cluster");

    std::cout << "[errors] listener=" << no_l.http_status << "(" << no_l.error_detail << ")"
              << " unhealthy=" << no_ep.http_status << "(" << no_ep.error_detail << ")"
              << " cluster=" << no_c.http_status << "(" << no_c.error_detail << ")\n";
    std::cout << "PASS: Scenario 3 verified failure codes at LDS/CDS/EDS boundaries.\n";
    return 0;
}

int runAllScenarios()
{
    if (runFullChainTraceScenario() != 0) {
        return 1;
    }
    if (runVhostAndPrefixMatchScenario() != 0) {
        return 1;
    }
    if (runMissingResourceAndUnhealthyScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 036 SCENARIOS PASSED\n";
    return 0;
}
