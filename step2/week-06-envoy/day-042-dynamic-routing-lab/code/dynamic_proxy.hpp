#pragma once

#include "endpoint_pool.hpp"
#include "lab_types.hpp"
#include "outlier_monitor.hpp"
#include "overload_guard.hpp"
#include "xds_sync_agent.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// 周复盘组合代理：串联 xDS 校验/ACK/NACK、Warming 依赖激活、EDS 优雅排空、Outlier 摘除与 Overload 保护。
class DynamicProxy {
public:
    LabAck pushXdsBundle(const LabXdsBundle& bundle);
    bool pushEdsUpdate(const LabEdsUpdate& update);

    void setMemoryPressure(double pressure);
    LabProxyDecision handleRequest(const std::string& path, bool client_wants_keepalive = true);
    void finishRequest(const LabProxyDecision& dec, int upstream_http_status, int64_t now_ms);
    size_t tick(int64_t now_ms);

    const std::string& activeVersion() const { return xds_.activeVersion(); }
    bool hasWarmingBundle() const { return xds_.hasWarming(); }
    uint64_t ackCount() const { return xds_.ackCount(); }
    uint64_t nackCount() const { return xds_.nackCount(); }
    uint64_t overloadRejected503() const { return overload_.rejected503Count(); }
    bool isEndpointDraining(const std::string& eds_name, const std::string& ep_id) const;
    bool hasEndpoint(const std::string& eds_name, const std::string& ep_id) const;
    bool isEndpointEjected(const std::string& ep_id) const;

private:
    void activateBundle(const LabXdsBundle& bundle);

    XdsSyncAgent xds_;
    EndpointPool pool_;
    OutlierMonitor outlier_;
    OverloadGuard overload_;

    std::vector<LabRoute> active_routes_;
    std::map<std::string, std::string> active_cluster_to_eds_;
    std::map<uint64_t, std::string> request_eds_map_;
    uint64_t next_req_id_ = 1;
};
