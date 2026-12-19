#include "xds_client.hpp"

#include <set>

bool XdsClient::validateRoutes(const std::vector<XdsRouteEntry>& routes, std::string& err) const
{
    if (routes.empty()) {
        err = "route list must not be empty";
        return false;
    }
    std::set<std::string> seen_prefixes;
    for (const auto& r : routes) {
        if (r.prefix.empty() || r.prefix[0] != '/') {
            err = "invalid route prefix: '" + r.prefix + "'";
            return false;
        }
        if (r.target_cluster.empty()) {
            err = "route '" + r.prefix + "' references empty cluster";
            return false;
        }
        if (!seen_prefixes.insert(r.prefix).second) {
            err = "duplicate route prefix: '" + r.prefix + "'";
            return false;
        }
    }
    return true;
}

std::optional<DiscoveryRequest> XdsClient::onDiscoveryResponse(const DiscoveryResponse& resp)
{
    // 过期乱序响应直接丢弃，不覆盖当前配置也不回发误导性的 ACK/NACK。
    if (resp.sequence > 0 && resp.sequence <= last_seen_seq_) {
        ++stats_.stale_dropped;
        return std::nullopt;
    }
    last_seen_seq_ = resp.sequence;

    std::string err;
    if (!validateRoutes(resp.routes, err)) {
        ++stats_.nack_count;
        // 核心 xDS 协议不变量：NACK 携带最新 nonce（告知控制面该次响应已处理），
        // 但 version_info 必须继续保持上一个已知良好版本（active_version）。
        return DiscoveryRequest{
            resp.type_url,
            stats_.active_version,
            resp.nonce,
            err
        };
    }

    active_routes_ = resp.routes;
    stats_.active_version = resp.version_info;
    ++stats_.ack_count;
    return DiscoveryRequest{
        resp.type_url,
        stats_.active_version,
        resp.nonce,
        ""
    };
}

std::string XdsClient::resolveCluster(std::string_view path) const
{
    const XdsRouteEntry* best = nullptr;
    for (const auto& r : active_routes_) {
        if (path.rfind(r.prefix, 0) == 0) {
            if (best == nullptr || r.prefix.size() > best->prefix.size()) {
                best = &r;
            }
        }
    }
    return (best == nullptr) ? "" : best->target_cluster;
}
