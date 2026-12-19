#include "endpoint_pool.hpp"

void EndpointPool::applyEds(const LabEdsUpdate& update)
{
    auto& eps = pools_[update.eds_name];
    std::set<std::string> desired_ids;
    for (const auto& d : update.endpoints) {
        desired_ids.insert(d.id);
    }

    for (auto& existing : eps) {
        if (desired_ids.count(existing.id) == 0) {
            existing.draining = true;
        } else {
            for (const auto& d : update.endpoints) {
                if (d.id == existing.id) {
                    existing.weight = d.weight;
                    existing.draining = false;
                    break;
                }
            }
        }
    }
    for (const auto& d : update.endpoints) {
        if (!hasEndpoint(update.eds_name, d.id)) {
            LabEndpoint added = d;
            added.draining = false;
            added.active_requests = 0;
            eps.push_back(std::move(added));
        }
    }
    reapDrained(eps);
}

std::set<std::string> EndpointPool::readyEdsNames() const
{
    std::set<std::string> out;
    for (const auto& [name, eps] : pools_) {
        (void)eps;
        out.insert(name);
    }
    return out;
}

std::string EndpointPool::pickEndpoint(const std::string& eds_name,
                                       const std::set<std::string>& ejected_ids,
                                       bool allow_panic_fallback)
{
    auto it = pools_.find(eds_name);
    if (it == pools_.end()) {
        return "";
    }
    const auto& eps = it->second;
    std::vector<std::string> expanded;
    for (const auto& ep : eps) {
        if (ep.draining || ep.weight == 0) {
            continue;
        }
        if (!allow_panic_fallback && ejected_ids.count(ep.id) > 0) {
            continue;
        }
        for (uint32_t w = 0; w < ep.weight; ++w) {
            expanded.push_back(ep.id);
        }
    }
    if (expanded.empty()) {
        return "";
    }
    size_t& cursor = rr_cursors_[eds_name];
    const std::string chosen = expanded[cursor % expanded.size()];
    cursor = (cursor + 1) % expanded.size();
    return chosen;
}

void EndpointPool::beginRequest(const std::string& eds_name, const std::string& endpoint_id)
{
    auto it = pools_.find(eds_name);
    if (it == pools_.end()) {
        return;
    }
    for (auto& ep : it->second) {
        if (ep.id == endpoint_id) {
            ++ep.active_requests;
            return;
        }
    }
}

void EndpointPool::endRequest(const std::string& eds_name, const std::string& endpoint_id)
{
    auto it = pools_.find(eds_name);
    if (it == pools_.end()) {
        return;
    }
    for (auto& ep : it->second) {
        if (ep.id == endpoint_id && ep.active_requests > 0) {
            --ep.active_requests;
            break;
        }
    }
    reapDrained(it->second);
}

void EndpointPool::reapDrained(std::vector<LabEndpoint>& eps)
{
    for (auto it = eps.begin(); it != eps.end();) {
        if (it->draining && it->active_requests == 0) {
            it = eps.erase(it);
        } else {
            ++it;
        }
    }
}

bool EndpointPool::hasEndpoint(const std::string& eds_name, const std::string& endpoint_id) const
{
    auto it = pools_.find(eds_name);
    if (it == pools_.end()) {
        return false;
    }
    for (const auto& ep : it->second) {
        if (ep.id == endpoint_id) {
            return true;
        }
    }
    return false;
}

bool EndpointPool::isDraining(const std::string& eds_name, const std::string& endpoint_id) const
{
    auto it = pools_.find(eds_name);
    if (it == pools_.end()) {
        return false;
    }
    for (const auto& ep : it->second) {
        if (ep.id == endpoint_id) {
            return ep.draining;
        }
    }
    return false;
}

std::vector<std::string> EndpointPool::allEndpointIds(const std::string& eds_name) const
{
    std::vector<std::string> out;
    auto it = pools_.find(eds_name);
    if (it == pools_.end()) {
        return out;
    }
    for (const auto& ep : it->second) {
        out.push_back(ep.id);
    }
    return out;
}
