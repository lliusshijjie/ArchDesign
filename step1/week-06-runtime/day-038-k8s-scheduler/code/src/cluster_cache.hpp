// cluster_cache.hpp
//
// 权威 API Server 状态与 Informer 本地缓存：支持 Assume/Forget 乐观预占与版本冲突检测。

#pragma once

#include <map>
#include <string>

#include "common.hpp"

namespace archdesign {

class ClusterCache {
public:
    void add_node(Node node);
    void sync_informer();
    void mutate_server_directly(const std::string& node_name, const Resources& extra_used);

    // 乐观预占与回滚（仅修改 informer cache）。
    bool assume_pod(const Pod& pod, const std::string& node_name);
    void forget_pod(const std::string& pod_id);

    // 乐观并发绑定（CAS 校验 resource_version）。
    BindResult try_bind(const Pod& pod, const std::string& node_name,
                        std::uint64_t expected_version);
    bool evict_pod(const std::string& pod_id);

    const std::map<std::string, Node>& cached_nodes() const;
    const std::map<std::string, Pod>& cached_pods() const;
    const std::map<std::string, Node>& server_nodes() const;
    const std::map<std::string, Pod>& server_pods() const;

private:
    std::map<std::string, Node> server_nodes_;
    std::map<std::string, Pod> server_pods_;
    std::map<std::string, Node> cache_nodes_;
    std::map<std::string, Pod> cache_pods_;
};

}  // namespace archdesign
