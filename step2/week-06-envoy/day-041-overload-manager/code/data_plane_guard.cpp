#include "data_plane_guard.hpp"

DataPlaneGuard::DataPlaneGuard(const OverloadManager& manager) : manager_(manager) {}

IngressDecision DataPlaneGuard::admitRequest(std::string_view path, bool client_wants_keepalive)
{
    ++metrics_.total_requests;
    IngressDecision dec;
    dec.keep_alive = client_wants_keepalive;

    // 探针端点豁免过载拒绝，避免监控系统误杀正在自愈的代理实例。
    if (path == "/healthz") {
        ++metrics_.allowed_requests;
        ++metrics_.health_bypass_allowed;
        dec.reason = "health_bypass";
        return dec;
    }

    if (manager_.isActionActive(OverloadAction::kStopAcceptingRequests)) {
        dec.allowed = false;
        dec.http_status = 503;
        dec.keep_alive = false;
        dec.reason = "overload_stop_accepting_requests";
        ++metrics_.rejected_503_overload;
        return dec;
    }

    if (manager_.isActionActive(OverloadAction::kDisableKeepalive) && dec.keep_alive) {
        dec.keep_alive = false;
        dec.reason = "overload_disable_keepalive";
        ++metrics_.keepalive_disabled_count;
    } else {
        dec.reason = "ok";
    }
    ++metrics_.allowed_requests;
    return dec;
}
