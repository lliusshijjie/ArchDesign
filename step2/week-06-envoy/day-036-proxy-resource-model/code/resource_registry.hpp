#pragma once

#include "resource_types.hpp"

#include <cstdint>
#include <map>
#include <string>

// 管理 Envoy 四类核心动态资源快照：Listener(LDS)、RouteConfiguration(RDS)、
// Cluster(CDS) 与 ClusterLoadAssignment(EDS)。
class ResourceRegistry {
public:
    void upsertListener(ListenerResource listener);
    void upsertRouteConfig(RouteConfigResource route_config);
    void upsertCluster(ClusterResource cluster);
    void upsertEndpoints(ClusterLoadAssignment cla);

    const ListenerResource* findListener(const std::string& address, uint16_t port) const;
    const RouteConfigResource* findRouteConfig(const std::string& name) const;
    const ClusterResource* findCluster(const std::string& name) const;
    const ClusterLoadAssignment* findEndpoints(const std::string& eds_name) const;

private:
    std::map<std::string, ListenerResource> listeners_;
    std::map<std::string, RouteConfigResource> route_configs_;
    std::map<std::string, ClusterResource> clusters_;
    std::map<std::string, ClusterLoadAssignment> endpoints_;
};
