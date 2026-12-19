#include "request_router.hpp"

#include <vector>

RequestRouter::RequestRouter(const ResourceRegistry& registry) : registry_(registry) {}

bool RequestRouter::matchDomain(std::string_view pattern, std::string_view host)
{
    if (pattern == "*" || pattern == host) {
        return true;
    }
    if (pattern.size() >= 2 && pattern[0] == '*' && pattern[1] == '.') {
        const std::string_view suffix = pattern.substr(1);  // ".example.com"
        return host.size() > suffix.size() &&
               host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0;
    }
    return false;
}

int RequestRouter::domainSpecificity(std::string_view pattern)
{
    if (pattern == "*") {
        return 0;
    }
    if (pattern.size() >= 2 && pattern[0] == '*' && pattern[1] == '.') {
        return static_cast<int>(pattern.size());
    }
    return 10000 + static_cast<int>(pattern.size());
}

const VirtualHost* RequestRouter::selectVirtualHost(const RouteConfigResource& rc,
                                                    std::string_view host) const
{
    const VirtualHost* best = nullptr;
    int best_score = -1;
    for (const auto& vh : rc.virtual_hosts) {
        for (const auto& d : vh.domains) {
            if (matchDomain(d, host)) {
                const int score = domainSpecificity(d);
                if (score > best_score) {
                    best_score = score;
                    best = &vh;
                }
            }
        }
    }
    return best;
}

const RouteRule* RequestRouter::selectRouteRule(const VirtualHost& vhost,
                                                std::string_view path) const
{
    const RouteRule* best = nullptr;
    int best_score = -1;
    for (const auto& rule : vhost.routes) {
        if (rule.match_type == RouteMatchType::kExact && path == rule.path_pattern) {
            return &rule;
        }
        if (rule.match_type == RouteMatchType::kPrefix &&
            path.rfind(rule.path_pattern, 0) == 0) {
            const int score = static_cast<int>(rule.path_pattern.size());
            if (score > best_score) {
                best_score = score;
                best = &rule;
            }
        }
    }
    return best;
}

const EndpointResource* RequestRouter::selectWeightedEndpoint(const ClusterLoadAssignment& cla)
{
    std::vector<const EndpointResource*> healthy;
    for (const auto& ep : cla.endpoints) {
        if (ep.healthy && ep.weight > 0) {
            for (uint32_t w = 0; w < ep.weight; ++w) {
                healthy.push_back(&ep);
            }
        }
    }
    if (healthy.empty()) {
        return nullptr;
    }
    size_t& cursor = rr_cursors_[cla.cluster_name];
    const EndpointResource* chosen = healthy[cursor % healthy.size()];
    cursor = (cursor + 1) % healthy.size();
    return chosen;
}

ForwardDecision RequestRouter::route(const HttpRequest& req)
{
    ForwardDecision dec;
    dec.upstream_path = req.path;

    // 1. LDS：按监听地址与端口定位 Listener。
    const ListenerResource* listener = registry_.findListener(req.listener_address, req.listener_port);
    if (listener == nullptr) {
        dec.http_status = 404;
        dec.error_detail = "listener_not_found";
        return dec;
    }
    dec.listener_name = listener->name;
    dec.trace.push_back("LDS:" + listener->name);

    // 2. RDS：根据 Listener 绑定的 RouteConfiguration 匹配 VirtualHost 与 RouteRule。
    const RouteConfigResource* rc = registry_.findRouteConfig(listener->route_config_name);
    if (rc == nullptr) {
        dec.http_status = 503;
        dec.error_detail = "route_config_missing";
        return dec;
    }
    dec.route_config_name = rc->name;
    dec.trace.push_back("RDS:" + rc->name);

    const VirtualHost* vh = selectVirtualHost(*rc, req.host);
    if (vh == nullptr) {
        dec.http_status = 404;
        dec.error_detail = "virtual_host_not_found";
        return dec;
    }
    dec.virtual_host_name = vh->name;
    dec.trace.push_back("VHOST:" + vh->name);

    const RouteRule* rule = selectRouteRule(*vh, req.path);
    if (rule == nullptr) {
        dec.http_status = 404;
        dec.error_detail = "route_not_found";
        return dec;
    }
    if (!rule->prefix_rewrite.empty() && rule->match_type == RouteMatchType::kPrefix) {
        dec.upstream_path = rule->prefix_rewrite + req.path.substr(rule->path_pattern.size());
    }
    dec.matched_cluster = rule->target_cluster;
    dec.trace.push_back("ROUTE:" + rule->path_pattern + "->" + rule->target_cluster);

    // 3. CDS：确认目标 Cluster 存在并获取其 EDS 服务名。
    const ClusterResource* cluster = registry_.findCluster(rule->target_cluster);
    if (cluster == nullptr) {
        dec.http_status = 503;
        dec.error_detail = "cluster_not_found";
        return dec;
    }
    dec.trace.push_back("CDS:" + cluster->name);

    // 4. EDS：选取健康且带权重的 Endpoint。
    const std::string& eds_key = cluster->eds_service_name.empty() ? cluster->name : cluster->eds_service_name;
    const ClusterLoadAssignment* cla = registry_.findEndpoints(eds_key);
    if (cla == nullptr) {
        dec.http_status = 503;
        dec.error_detail = "eds_endpoints_missing";
        return dec;
    }
    const EndpointResource* ep = selectWeightedEndpoint(*cla);
    if (ep == nullptr) {
        dec.http_status = 503;
        dec.error_detail = "no_healthy_upstream";
        return dec;
    }
    dec.selected_endpoint_id = ep->endpoint_id;
    dec.selected_address = ep->address + ":" + std::to_string(ep->port);
    dec.trace.push_back("EDS:" + ep->endpoint_id);
    dec.http_status = 200;
    return dec;
}
