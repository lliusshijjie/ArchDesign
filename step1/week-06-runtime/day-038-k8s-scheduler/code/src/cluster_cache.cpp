#include "cluster_cache.hpp"

#include <algorithm>

namespace archdesign {

void ClusterCache::add_node(Node node) {
    const std::string name = node.name;
    server_nodes_[name] = node;
    cache_nodes_[name] = node;
}

void ClusterCache::sync_informer() {
    cache_nodes_ = server_nodes_;
    cache_pods_ = server_pods_;
}

void ClusterCache::mutate_server_directly(const std::string& node_name,
                                          const Resources& extra_used) {
    auto it = server_nodes_.find(node_name);
    if (it == server_nodes_.end()) return;
    it->second.used = it->second.used + extra_used;
    ++it->second.resource_version;
}

bool ClusterCache::assume_pod(const Pod& pod, const std::string& node_name) {
    auto it = cache_nodes_.find(node_name);
    if (it == cache_nodes_.end()) return false;
    if (!it->second.free_resources().fits(pod.requests)) return false;

    Pod copy = pod;
    copy.assigned_node = node_name;
    it->second.used = it->second.used + pod.requests;
    it->second.pods.push_back(pod.id);
    cache_pods_[pod.id] = std::move(copy);
    return true;
}

void ClusterCache::forget_pod(const std::string& pod_id) {
    auto pit = cache_pods_.find(pod_id);
    if (pit == cache_pods_.end()) return;
    const std::string node_name = pit->second.assigned_node;
    auto nit = cache_nodes_.find(node_name);
    if (nit != cache_nodes_.end()) {
        nit->second.used = nit->second.used - pit->second.requests;
        auto& v = nit->second.pods;
        v.erase(std::remove(v.begin(), v.end(), pod_id), v.end());
    }
    cache_pods_.erase(pit);
}

BindResult ClusterCache::try_bind(const Pod& pod, const std::string& node_name,
                                  std::uint64_t expected_version) {
    auto it = server_nodes_.find(node_name);
    if (it == server_nodes_.end()) return BindResult::NodeNotFound;
    if (it->second.resource_version != expected_version) return BindResult::VersionConflict;
    if (!it->second.free_resources().fits(pod.requests)) return BindResult::InsufficientResources;

    Pod bound = pod;
    bound.assigned_node = node_name;
    it->second.used = it->second.used + pod.requests;
    it->second.pods.push_back(pod.id);
    ++it->second.resource_version;
    server_pods_[pod.id] = bound;

    // 同步单节点到 informer cache。
    cache_nodes_[node_name] = it->second;
    cache_pods_[pod.id] = std::move(bound);
    return BindResult::Ok;
}

bool ClusterCache::evict_pod(const std::string& pod_id) {
    auto pit = server_pods_.find(pod_id);
    if (pit == server_pods_.end()) return false;
    const std::string node_name = pit->second.assigned_node;
    const Resources req = pit->second.requests;
    server_pods_.erase(pit);

    auto nit = server_nodes_.find(node_name);
    if (nit != server_nodes_.end()) {
        nit->second.used = nit->second.used - req;
        auto& v = nit->second.pods;
        v.erase(std::remove(v.begin(), v.end(), pod_id), v.end());
        ++nit->second.resource_version;
        cache_nodes_[node_name] = nit->second;
    }
    cache_pods_.erase(pod_id);
    return true;
}

const std::map<std::string, Node>& ClusterCache::cached_nodes() const { return cache_nodes_; }
const std::map<std::string, Pod>& ClusterCache::cached_pods() const { return cache_pods_; }
const std::map<std::string, Node>& ClusterCache::server_nodes() const { return server_nodes_; }
const std::map<std::string, Pod>& ClusterCache::server_pods() const { return server_pods_; }

}  // namespace archdesign
