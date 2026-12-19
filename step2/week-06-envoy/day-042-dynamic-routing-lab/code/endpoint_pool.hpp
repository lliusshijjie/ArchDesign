#pragma once

#include "lab_types.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

// 管理所有 EDS 端点池：支持动态增删、优雅排空（draining）以及配合 Outlier 集合做加权轮询。
class EndpointPool {
public:
    void applyEds(const LabEdsUpdate& update);
    std::set<std::string> readyEdsNames() const;

    std::string pickEndpoint(const std::string& eds_name,
                             const std::set<std::string>& ejected_ids,
                             bool allow_panic_fallback);
    void beginRequest(const std::string& eds_name, const std::string& endpoint_id);
    void endRequest(const std::string& eds_name, const std::string& endpoint_id);

    bool hasEndpoint(const std::string& eds_name, const std::string& endpoint_id) const;
    bool isDraining(const std::string& eds_name, const std::string& endpoint_id) const;
    std::vector<std::string> allEndpointIds(const std::string& eds_name) const;

private:
    void reapDrained(std::vector<LabEndpoint>& eps);

    std::map<std::string, std::vector<LabEndpoint>> pools_;
    std::map<std::string, size_t> rr_cursors_;
};
