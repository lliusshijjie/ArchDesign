#include "endpoint_manager.hpp"

#include <set>

EndpointManager::EndpointManager(LbPolicy policy) : lb_(policy) {}

void EndpointManager::applyEdsSnapshot(const std::vector<EndpointInfo>& desired)
{
    std::set<std::string> desired_ids;
    for (const auto& d : desired) {
        desired_ids.insert(d.id);
    }

    // 1. 仍在 desired 中的保留并更新 weight/healthy（若曾处于 draining 则恢复接流）；
    //    不在 desired 中的标记 draining=true（拒接新请求，等待在途请求完成）。
    for (auto& existing : endpoints_) {
        if (desired_ids.count(existing.id) == 0) {
            existing.draining = true;
        } else {
            for (const auto& d : desired) {
                if (d.id == existing.id) {
                    existing.weight = d.weight;
                    existing.healthy = d.healthy;
                    existing.draining = false;
                    break;
                }
            }
        }
    }

    // 2. 新增 previously unseen 的端点。
    for (const auto& d : desired) {
        if (!hasEndpoint(d.id)) {
            EndpointInfo added = d;
            added.draining = false;
            added.active_requests = 0;
            added.total_assigned = 0;
            added.total_completed = 0;
            endpoints_.push_back(std::move(added));
        }
    }

    reapDrainedEndpoints();
}

RequestHandle EndpointManager::startRequest()
{
    const int idx = lb_.pickEndpoint(endpoints_);
    if (idx < 0) {
        return RequestHandle{0, "", false};
    }
    EndpointInfo& ep = endpoints_[static_cast<size_t>(idx)];
    ++ep.active_requests;
    ++ep.total_assigned;
    RequestHandle h{next_req_id_++, ep.id, true};
    in_flight_.push_back(h);
    return h;
}

bool EndpointManager::completeRequest(uint64_t request_id)
{
    for (auto it = in_flight_.begin(); it != in_flight_.end(); ++it) {
        if (it->request_id == request_id) {
            const std::string ep_id = it->endpoint_id;
            in_flight_.erase(it);
            for (auto& ep : endpoints_) {
                if (ep.id == ep_id) {
                    if (ep.active_requests > 0) {
                        --ep.active_requests;
                    }
                    ++ep.total_completed;
                    break;
                }
            }
            ++completed_requests_;
            reapDrainedEndpoints();
            return true;
        }
    }
    return false;
}

void EndpointManager::reapDrainedEndpoints()
{
    for (auto it = endpoints_.begin(); it != endpoints_.end();) {
        if (it->draining && it->active_requests == 0) {
            it = endpoints_.erase(it);
        } else {
            ++it;
        }
    }
}

bool EndpointManager::hasEndpoint(const std::string& id) const
{
    return findEndpoint(id) != nullptr;
}

const EndpointInfo* EndpointManager::findEndpoint(const std::string& id) const
{
    for (const auto& ep : endpoints_) {
        if (ep.id == id) {
            return &ep;
        }
    }
    return nullptr;
}

size_t EndpointManager::activeEndpointCount() const
{
    size_t cnt = 0;
    for (const auto& ep : endpoints_) {
        if (ep.healthy && !ep.draining && ep.weight > 0) {
            ++cnt;
        }
    }
    return cnt;
}

size_t EndpointManager::drainingEndpointCount() const
{
    size_t cnt = 0;
    for (const auto& ep : endpoints_) {
        if (ep.draining) {
            ++cnt;
        }
    }
    return cnt;
}
