#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct XdsRouteEntry {
    std::string prefix;
    std::string target_cluster;
};

struct DiscoveryResponse {
    std::string type_url = "type.googleapis.com/envoy.config.route.v3.RouteConfiguration";
    std::string version_info;
    std::string nonce;
    uint64_t sequence = 0;  // 仅用于模拟控制面严格递增投递序以识别过期响应
    std::vector<XdsRouteEntry> routes;
};

struct DiscoveryRequest {
    std::string type_url;
    std::string version_info;   // ACK 时为新版本；NACK 时必须保留最后已知良好版本（LKG）！
    std::string response_nonce; // 无论 ACK 还是 NACK，都必须回显收到的最新 nonce
    std::string error_detail;   // 非空表示 NACK
};

struct XdsClientStats {
    uint64_t ack_count = 0;
    uint64_t nack_count = 0;
    uint64_t stale_dropped = 0;
    std::string active_version;
};
