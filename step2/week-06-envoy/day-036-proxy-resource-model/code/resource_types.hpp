#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct ListenerResource {
    std::string name;
    std::string bind_address;
    uint16_t port = 0;
    std::string route_config_name;
};

enum class RouteMatchType {
    kExact,
    kPrefix
};

struct RouteRule {
    RouteMatchType match_type = RouteMatchType::kPrefix;
    std::string path_pattern;
    std::string target_cluster;
    std::string prefix_rewrite;
};

struct VirtualHost {
    std::string name;
    std::vector<std::string> domains;  // 支持精确域名、"*.example.com" 和通配符 "*"
    std::vector<RouteRule> routes;
};

struct RouteConfigResource {
    std::string name;
    std::vector<VirtualHost> virtual_hosts;
};

struct ClusterResource {
    std::string name;
    std::string eds_service_name;
};

struct EndpointResource {
    std::string endpoint_id;
    std::string address;
    uint16_t port = 0;
    uint32_t weight = 1;
    bool healthy = true;
};

struct ClusterLoadAssignment {
    std::string cluster_name;
    std::vector<EndpointResource> endpoints;
};

struct HttpRequest {
    std::string listener_address;
    uint16_t listener_port = 0;
    std::string host;
    std::string path;
};

struct ForwardDecision {
    int http_status = 500;
    std::string error_detail;
    std::string listener_name;
    std::string route_config_name;
    std::string virtual_host_name;
    std::string matched_cluster;
    std::string selected_endpoint_id;
    std::string selected_address;
    std::string upstream_path;
    std::vector<std::string> trace;
};
