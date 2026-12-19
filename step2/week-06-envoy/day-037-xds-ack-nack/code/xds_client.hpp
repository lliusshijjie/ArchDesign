#pragma once

#include "xds_types.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// 模拟 Envoy gRPC xDS 订阅端（对应 grpc_subscription_impl.cc）：
// - 校验每份 DiscoveryResponse
// - 合法时原子替换 active_routes_ 并回发 ACK(new_version, new_nonce)
// - 非法时保留 Last Known Good 配置并回发 NACK(old_lkg_version, new_nonce, error_detail)
// - 丢弃过期乱序响应（sequence <= last_seen_seq_）
class XdsClient {
public:
    std::optional<DiscoveryRequest> onDiscoveryResponse(const DiscoveryResponse& resp);
    std::string resolveCluster(std::string_view path) const;

    const XdsClientStats& stats() const { return stats_; }
    const std::string& activeVersion() const { return stats_.active_version; }
    const std::vector<XdsRouteEntry>& activeRoutes() const { return active_routes_; }

private:
    bool validateRoutes(const std::vector<XdsRouteEntry>& routes, std::string& err) const;

    uint64_t last_seen_seq_ = 0;
    std::vector<XdsRouteEntry> active_routes_;
    XdsClientStats stats_;
};
