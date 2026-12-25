#include "registry.hpp"

#include <utility>

namespace archdesign {

std::uint64_t ServiceRegistry::publish(const std::string& service,
                                       std::vector<Endpoint> endpoints) {
    DiscoverySnapshot& snap = snapshots_[service];
    snap.service = service;
    ++snap.version;
    snap.endpoints = std::move(endpoints);

    if (available_) {
        auto it = watchers_.find(service);
        if (it != watchers_.end()) {
            for (const Watcher& cb : it->second) {
                cb(snap);
            }
        }
    }
    return snap.version;
}

void ServiceRegistry::subscribe(const std::string& service, Watcher watcher) {
    auto it = snapshots_.find(service);
    if (available_ && it != snapshots_.end()) {
        watcher(it->second);
    }
    watchers_[service].push_back(std::move(watcher));
}

std::optional<DiscoverySnapshot> ServiceRegistry::latest(const std::string& service) const {
    if (!available_) return std::nullopt;
    auto it = snapshots_.find(service);
    if (it == snapshots_.end()) return std::nullopt;
    return it->second;
}

void ServiceRegistry::set_available(bool available) { available_ = available; }

bool ServiceRegistry::available() const { return available_; }

}  // namespace archdesign
