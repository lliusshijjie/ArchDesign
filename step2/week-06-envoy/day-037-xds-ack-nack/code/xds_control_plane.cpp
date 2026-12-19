#include "xds_control_plane.hpp"

DiscoveryResponse XdsControlPlane::pushSnapshot(std::string version_info,
                                                std::vector<XdsRouteEntry> routes)
{
    const uint64_t seq = next_seq_++;
    return DiscoveryResponse{
        "type.googleapis.com/envoy.config.route.v3.RouteConfiguration",
        std::move(version_info),
        "nonce-" + std::to_string(next_nonce_++),
        seq,
        std::move(routes)
    };
}

void XdsControlPlane::receiveRequest(DiscoveryRequest req)
{
    received_requests_.push_back(std::move(req));
}
