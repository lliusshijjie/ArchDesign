#pragma once

#include "warming_types.hpp"

#include <cstdint>
#include <map>
#include <string>

// 模拟 Envoy ListenerManager / ClusterManager 的 Warming 门控状态机：
// - 资源依赖（LDS->RDS、CDS->EDS）未就绪时停留在 warming_，绝不替换正在接流量的 active_
// - 依赖到达后原子提升至 active_
// - 等待超时则丢弃 warming_ 并保留原有 active_ 不受影响
class WarmingManager {
public:
    explicit WarmingManager(int64_t init_timeout_ms = 100);

    // 下发 LDS / RDS / CDS / EDS 更新。
    void onListenerUpdate(WarmingListener listener, int64_t now_ms);
    void onRouteConfigUpdate(WarmingRouteConfig rds);
    void onClusterUpdate(WarmingCluster cluster, int64_t now_ms);
    void onEndpointsUpdate(WarmingEndpoints eds);

    // 推进时钟，清理超时的 warming 资源。
    size_t tickTimeouts(int64_t now_ms);

    // 数据面查询当前生效的 active 快照（绝不暴露 warming 中的半成品）。
    std::string activeListenerVersion(const std::string& name) const;
    std::string activeClusterVersion(const std::string& name) const;
    std::string routeTraffic(const std::string& listener_name) const;

    ResourcePhase listenerWarmingPhase(const std::string& name) const;
    ResourcePhase clusterWarmingPhase(const std::string& name) const;
    size_t warmingListenerCount() const { return warming_listeners_.size(); }
    size_t warmingClusterCount() const { return warming_clusters_.size(); }
    const WarmingStats& stats() const { return stats_; }

private:
    void tryPromoteListener(const std::string& name);
    void tryPromoteCluster(const std::string& name);

    int64_t init_timeout_ms_ = 100;
    std::map<std::string, WarmingListener> active_listeners_;
    std::map<std::string, WarmingListener> warming_listeners_;
    std::map<std::string, WarmingRouteConfig> route_configs_;

    std::map<std::string, WarmingCluster> active_clusters_;
    std::map<std::string, WarmingCluster> warming_clusters_;
    std::map<std::string, WarmingEndpoints> endpoints_;

    WarmingStats stats_;
};
