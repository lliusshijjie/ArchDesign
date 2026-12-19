#pragma once

#include "resource_registry.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <string_view>

// 按 Envoy 数据面转发链路依次解析：Listener -> VirtualHost -> Route -> Cluster -> Healthy Endpoint。
class RequestRouter {
public:
    explicit RequestRouter(const ResourceRegistry& registry);

    ForwardDecision route(const HttpRequest& req);

private:
    static bool matchDomain(std::string_view pattern, std::string_view host);
    static int domainSpecificity(std::string_view pattern);
    const VirtualHost* selectVirtualHost(const RouteConfigResource& rc,
                                         std::string_view host) const;
    const RouteRule* selectRouteRule(const VirtualHost& vhost,
                                     std::string_view path) const;
    const EndpointResource* selectWeightedEndpoint(const ClusterLoadAssignment& cla);

    const ResourceRegistry& registry_;
    std::map<std::string, size_t> rr_cursors_;
};
