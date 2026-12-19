#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct LabRoute {
    std::string prefix;
    std::string cluster_name;
};

struct LabClusterDef {
    std::string name;
    std::string eds_name;
};

struct LabEndpoint {
    std::string id;
    uint32_t weight = 1;
    bool draining = false;
    uint32_t active_requests = 0;
};

struct LabEdsUpdate {
    std::string eds_name;
    std::string version;
    std::vector<LabEndpoint> endpoints;
};

struct LabXdsBundle {
    std::string version_info;
    std::string nonce;
    uint64_t sequence = 0;
    std::vector<LabRoute> routes;
    std::vector<LabClusterDef> clusters;
};

struct LabAck {
    bool is_nack = false;
    bool stale_ignored = false;
    bool warming = false;
    std::string reported_version;
    std::string response_nonce;
    std::string error_detail;
};

struct LabProxyDecision {
    int http_status = 500;
    bool keep_alive = true;
    std::string cluster_name;
    std::string endpoint_id;
    std::string active_version;
    std::string detail;
    uint64_t request_id = 0;
};
