#include "resource_registry.hpp"

void ResourceRegistry::upsertListener(ListenerResource listener)
{
    listeners_.insert_or_assign(listener.name, std::move(listener));
}

void ResourceRegistry::upsertRouteConfig(RouteConfigResource route_config)
{
    route_configs_.insert_or_assign(route_config.name, std::move(route_config));
}

void ResourceRegistry::upsertCluster(ClusterResource cluster)
{
    clusters_.insert_or_assign(cluster.name, std::move(cluster));
}

void ResourceRegistry::upsertEndpoints(ClusterLoadAssignment cla)
{
    endpoints_.insert_or_assign(cla.cluster_name, std::move(cla));
}

const ListenerResource* ResourceRegistry::findListener(const std::string& address, uint16_t port) const
{
    for (const auto& [name, listener] : listeners_) {
        (void)name;
        if (listener.port == port &&
            (listener.bind_address == address || listener.bind_address == "0.0.0.0")) {
            return &listener;
        }
    }
    return nullptr;
}

const RouteConfigResource* ResourceRegistry::findRouteConfig(const std::string& name) const
{
    auto it = route_configs_.find(name);
    return (it == route_configs_.end()) ? nullptr : &it->second;
}

const ClusterResource* ResourceRegistry::findCluster(const std::string& name) const
{
    auto it = clusters_.find(name);
    return (it == clusters_.end()) ? nullptr : &it->second;
}

const ClusterLoadAssignment* ResourceRegistry::findEndpoints(const std::string& eds_name) const
{
    auto it = endpoints_.find(eds_name);
    return (it == endpoints_.end()) ? nullptr : &it->second;
}
