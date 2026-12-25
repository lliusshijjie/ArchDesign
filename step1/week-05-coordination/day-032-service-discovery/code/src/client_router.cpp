#include "client_router.hpp"

#include <algorithm>

namespace archdesign {

ClientRouter::ClientRouter(LbPolicy policy, OutlierConfig outlier_cfg,
                           LocalityConfig locality_cfg, std::uint64_t seed)
    : balancer_(policy, seed), outlier_(outlier_cfg), locality_cfg_(std::move(locality_cfg)) {}

void ClientRouter::attach(ServiceRegistry& registry, const std::string& service) {
    registry.subscribe(service, [this](const DiscoverySnapshot& snap) { apply_snapshot(snap); });
}

void ClientRouter::apply_snapshot(const DiscoverySnapshot& snapshot) {
    // 忽略旧版本或重复版本快照。
    if (snapshot.version <= current_version_) return;
    current_version_ = snapshot.version;
    cached_endpoints_ = snapshot.endpoints;
}

RouteDecision ClientRouter::pick(Ms now_ms) {
    if (cached_endpoints_.empty()) return RouteDecision{};

    std::vector<Endpoint> usable;
    usable.reserve(cached_endpoints_.size());
    for (const auto& ep : cached_endpoints_) {
        if (ep.healthy && !outlier_.is_ejected(ep.id, now_ms)) {
            usable.push_back(ep);
        }
    }

    bool panic_mode = false;
    if (usable.empty()) {
        if (!locality_cfg_.enable_panic_mode) return RouteDecision{};
        panic_mode = true;
        usable = cached_endpoints_;
    }

    bool spilled_over = false;
    std::vector<Endpoint>* selected_pool = &usable;
    std::vector<Endpoint> local_usable;
    std::vector<Endpoint> remote_usable;

    if (!locality_cfg_.local_zone.empty()) {
        std::size_t total_local = 0;
        for (const auto& ep : cached_endpoints_) {
            if (ep.zone == locality_cfg_.local_zone) ++total_local;
        }
        for (const auto& ep : usable) {
            if (ep.zone == locality_cfg_.local_zone) {
                local_usable.push_back(ep);
            } else {
                remote_usable.push_back(ep);
            }
        }

        if (local_usable.empty() && !remote_usable.empty()) {
            selected_pool = &remote_usable;
            spilled_over = true;
        } else if (!local_usable.empty() && !remote_usable.empty() && total_local > 0) {
            const double health_pct =
                static_cast<double>(local_usable.size()) / static_cast<double>(total_local);
            const double local_share =
                std::min(1.0, health_pct * locality_cfg_.overprovisioning_factor);
            if (local_share >= 1.0) {
                selected_pool = &local_usable;
            } else {
                // 确定性比例分配：将 (1 - local_share) 流量溢出到远端可用区。
                spillover_accum_ += (1.0 - local_share);
                if (spillover_accum_ >= 1.0) {
                    spillover_accum_ -= 1.0;
                    selected_pool = &remote_usable;
                    spilled_over = true;
                } else {
                    selected_pool = &local_usable;
                }
            }
        } else if (!local_usable.empty()) {
            selected_pool = &local_usable;
        }
    }

    const std::string chosen = balancer_.pick(*selected_pool);
    return RouteDecision{!chosen.empty(), chosen, zone_of(chosen), spilled_over, panic_mode};
}

void ClientRouter::mark_started(const std::string& endpoint_id) { balancer_.on_start(endpoint_id); }

void ClientRouter::report(const std::string& endpoint_id, const CallOutcome& outcome, Ms now_ms) {
    balancer_.on_finish(endpoint_id, outcome.latency_ms);
    outlier_.record(endpoint_id, outcome.success, now_ms, cached_endpoints_.size());
}

std::uint64_t ClientRouter::current_version() const { return current_version_; }

std::size_t ClientRouter::cached_endpoint_count() const { return cached_endpoints_.size(); }

bool ClientRouter::is_ejected(const std::string& endpoint_id, Ms now_ms) const {
    return outlier_.is_ejected(endpoint_id, now_ms);
}

std::string ClientRouter::zone_of(const std::string& endpoint_id) const {
    for (const auto& ep : cached_endpoints_) {
        if (ep.id == endpoint_id) return ep.zone;
    }
    return "";
}

}  // namespace archdesign
