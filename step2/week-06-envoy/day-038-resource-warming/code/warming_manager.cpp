#include "warming_manager.hpp"

#include <vector>

WarmingManager::WarmingManager(int64_t init_timeout_ms) : init_timeout_ms_(init_timeout_ms) {}

void WarmingManager::onListenerUpdate(WarmingListener listener, int64_t now_ms)
{
    const std::string name = listener.name;
    listener.warming_deadline_ms = now_ms + init_timeout_ms_;
    warming_listeners_.insert_or_assign(name, std::move(listener));
    tryPromoteListener(name);
}

void WarmingManager::onRouteConfigUpdate(WarmingRouteConfig rds)
{
    const std::string rds_name = rds.name;
    route_configs_.insert_or_assign(rds_name, std::move(rds));

    // 检查所有等待该 RDS 的 warming Listener，依赖齐备则立刻原子激活。
    std::vector<std::string> candidates;
    for (const auto& [name, l] : warming_listeners_) {
        if (l.required_rds_name == rds_name) {
            candidates.push_back(name);
        }
    }
    for (const auto& name : candidates) {
        tryPromoteListener(name);
    }
}

void WarmingManager::onClusterUpdate(WarmingCluster cluster, int64_t now_ms)
{
    const std::string name = cluster.name;
    cluster.warming_deadline_ms = now_ms + init_timeout_ms_;
    warming_clusters_.insert_or_assign(name, std::move(cluster));
    tryPromoteCluster(name);
}

void WarmingManager::onEndpointsUpdate(WarmingEndpoints eds)
{
    const std::string eds_name = eds.eds_name;
    endpoints_.insert_or_assign(eds_name, std::move(eds));

    std::vector<std::string> candidates;
    for (const auto& [name, c] : warming_clusters_) {
        if (c.required_eds_name == eds_name) {
            candidates.push_back(name);
        }
    }
    for (const auto& name : candidates) {
        tryPromoteCluster(name);
    }
}

void WarmingManager::tryPromoteListener(const std::string& name)
{
    auto it = warming_listeners_.find(name);
    if (it == warming_listeners_.end()) {
        return;
    }
    if (route_configs_.find(it->second.required_rds_name) == route_configs_.end()) {
        return;
    }
    active_listeners_.insert_or_assign(name, std::move(it->second));
    warming_listeners_.erase(it);
    ++stats_.listener_promotions;
}

void WarmingManager::tryPromoteCluster(const std::string& name)
{
    auto it = warming_clusters_.find(name);
    if (it == warming_clusters_.end()) {
        return;
    }
    if (endpoints_.find(it->second.required_eds_name) == endpoints_.end()) {
        return;
    }
    active_clusters_.insert_or_assign(name, std::move(it->second));
    warming_clusters_.erase(it);
    ++stats_.cluster_promotions;
}

size_t WarmingManager::tickTimeouts(int64_t now_ms)
{
    size_t expired = 0;
    for (auto it = warming_listeners_.begin(); it != warming_listeners_.end();) {
        if (now_ms >= it->second.warming_deadline_ms) {
            it = warming_listeners_.erase(it);
            ++stats_.warming_timeouts;
            ++expired;
        } else {
            ++it;
        }
    }
    for (auto it = warming_clusters_.begin(); it != warming_clusters_.end();) {
        if (now_ms >= it->second.warming_deadline_ms) {
            it = warming_clusters_.erase(it);
            ++stats_.warming_timeouts;
            ++expired;
        } else {
            ++it;
        }
    }
    return expired;
}

std::string WarmingManager::activeListenerVersion(const std::string& name) const
{
    auto it = active_listeners_.find(name);
    return (it == active_listeners_.end()) ? "" : it->second.version;
}

std::string WarmingManager::activeClusterVersion(const std::string& name) const
{
    auto it = active_clusters_.find(name);
    return (it == active_clusters_.end()) ? "" : it->second.version;
}

std::string WarmingManager::routeTraffic(const std::string& listener_name) const
{
    auto lit = active_listeners_.find(listener_name);
    if (lit == active_listeners_.end()) {
        return "NO_LISTENER";
    }
    auto rit = route_configs_.find(lit->second.required_rds_name);
    if (rit == route_configs_.end()) {
        return "NO_RDS";
    }
    auto cit = active_clusters_.find(rit->second.target_cluster);
    if (cit == active_clusters_.end()) {
        return "CLUSTER_NOT_ACTIVE";
    }
    auto eit = endpoints_.find(cit->second.required_eds_name);
    if (eit == endpoints_.end() || eit->second.addresses.empty()) {
        return "NO_ENDPOINTS";
    }
    return cit->second.version + "@" + eit->second.addresses.front();
}

ResourcePhase WarmingManager::listenerWarmingPhase(const std::string& name) const
{
    if (warming_listeners_.find(name) != warming_listeners_.end()) {
        return ResourcePhase::kWarming;
    }
    if (active_listeners_.find(name) != active_listeners_.end()) {
        return ResourcePhase::kActive;
    }
    return ResourcePhase::kMissing;
}

ResourcePhase WarmingManager::clusterWarmingPhase(const std::string& name) const
{
    if (warming_clusters_.find(name) != warming_clusters_.end()) {
        return ResourcePhase::kWarming;
    }
    if (active_clusters_.find(name) != active_clusters_.end()) {
        return ResourcePhase::kActive;
    }
    return ResourcePhase::kMissing;
}
