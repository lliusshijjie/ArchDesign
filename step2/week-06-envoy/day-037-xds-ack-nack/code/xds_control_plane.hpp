#pragma once

#include "xds_types.hpp"

#include <cstdint>
#include <string>
#include <vector>

// 模拟 xDS 控制面：生成带 version_info 与唯一 nonce 的 DiscoveryResponse，并记录收到的 ACK/NACK。
class XdsControlPlane {
public:
    DiscoveryResponse pushSnapshot(std::string version_info,
                                   std::vector<XdsRouteEntry> routes);
    void receiveRequest(DiscoveryRequest req);

    const std::vector<DiscoveryRequest>& receivedRequests() const { return received_requests_; }

private:
    uint64_t next_nonce_ = 1;
    uint64_t next_seq_ = 1;
    std::vector<DiscoveryRequest> received_requests_;
};
