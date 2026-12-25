// config_server.cpp
//
// Day 50 配置中心服务端实现。

#include "config_server.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

ConfigSnapshot ConfigServer::publish(const std::string& ns, const ConfigMap& values, Ms now_ms) {
    auto& state = namespaces_[ns];
    ConfigSnapshot snap;
    snap.ns = ns;
    snap.version = ++state.next_version;
    snap.values = values;
    snap.is_canary = false;
    snap.published_at_ms = now_ms;

    state.releases.push_back(snap);
    state.baseline = snap;
    state.canary.reset();

    notify_waiters(ns, now_ms);
    return snap;
}

ConfigSnapshot ConfigServer::rollback(const std::string& ns, Version target_version, Ms now_ms) {
    auto it = namespaces_.find(ns);
    if (it == namespaces_.end()) {
        throw std::invalid_argument("unknown namespace: " + ns);
    }
    auto& state = it->second;
    const ConfigSnapshot* found = nullptr;
    for (const auto& release : state.releases) {
        if (!release.is_canary && release.version == target_version) {
            found = &release;
            break;
        }
    }
    if (!found) {
        throw std::invalid_argument("target release version not found: " +
                                    std::to_string(target_version));
    }

    // 回滚必须生成新的单调递增版本号，防止客户端因 version <= current 忽略回滚。
    ConfigSnapshot snap;
    snap.ns = ns;
    snap.version = ++state.next_version;
    snap.values = found->values;
    snap.is_canary = false;
    snap.published_at_ms = now_ms;

    state.releases.push_back(snap);
    state.baseline = snap;
    state.canary.reset();

    notify_waiters(ns, now_ms);
    return snap;
}

ConfigSnapshot ConfigServer::publish_canary(const std::string& ns, const ConfigMap& overlay,
                                            const CanaryRule& rule, Ms now_ms) {
    auto& state = namespaces_[ns];
    ConfigMap merged = state.baseline ? state.baseline->values : ConfigMap{};
    for (const auto& [k, v] : overlay) {
        merged[k] = v;
    }

    ConfigSnapshot snap;
    snap.ns = ns;
    snap.version = ++state.next_version;
    snap.values = std::move(merged);
    snap.is_canary = true;
    snap.published_at_ms = now_ms;

    state.releases.push_back(snap);
    state.canary = CanaryState{snap, rule};

    notify_waiters(ns, now_ms);
    return snap;
}

ConfigSnapshot ConfigServer::promote_canary(const std::string& ns, Ms now_ms) {
    auto it = namespaces_.find(ns);
    if (it == namespaces_.end() || !it->second.canary.has_value()) {
        throw std::logic_error("no active canary for namespace: " + ns);
    }
    auto& state = it->second;
    ConfigSnapshot snap;
    snap.ns = ns;
    snap.version = ++state.next_version;
    snap.values = state.canary->snapshot.values;
    snap.is_canary = false;
    snap.published_at_ms = now_ms;

    state.releases.push_back(snap);
    state.baseline = snap;
    state.canary.reset();

    notify_waiters(ns, now_ms);
    return snap;
}

ConfigSnapshot ConfigServer::abort_canary(const std::string& ns, Ms now_ms) {
    auto it = namespaces_.find(ns);
    if (it == namespaces_.end() || !it->second.canary.has_value()) {
        throw std::logic_error("no active canary for namespace: " + ns);
    }
    auto& state = it->second;
    ConfigMap base_values = state.baseline ? state.baseline->values : ConfigMap{};

    ConfigSnapshot snap;
    snap.ns = ns;
    snap.version = ++state.next_version;
    snap.values = std::move(base_values);
    snap.is_canary = false;
    snap.published_at_ms = now_ms;

    state.releases.push_back(snap);
    state.baseline = snap;
    state.canary.reset();

    notify_waiters(ns, now_ms);
    return snap;
}

std::optional<ConfigSnapshot> ConfigServer::effective_snapshot(
    const std::string& ns, const ClientIdentity& client) const {
    auto it = namespaces_.find(ns);
    if (it == namespaces_.end()) {
        return std::nullopt;
    }
    const auto& state = it->second;
    if (state.canary.has_value() && canary_matches(ns, state.canary->rule, client)) {
        return state.canary->snapshot;
    }
    return state.baseline;
}

PollResult ConfigServer::pull(const std::string& ns, const ClientIdentity& client,
                              Ms now_ms) const {
    if (!available_) {
        return {PollStatus::ServerUnavailable, std::nullopt, now_ms};
    }
    auto snap = effective_snapshot(ns, client);
    if (!snap.has_value()) {
        return {PollStatus::NotModified, std::nullopt, now_ms};
    }
    return {PollStatus::Changed, std::move(snap), now_ms};
}

PollStatus ConfigServer::long_poll(const std::string& ns, const ClientIdentity& client,
                                   Version known_version, Ms timeout_ms, Ms now_ms,
                                   PollCallback callback) {
    if (!available_) {
        if (callback) {
            callback({PollStatus::ServerUnavailable, std::nullopt, now_ms});
        }
        return PollStatus::ServerUnavailable;
    }
    auto snap = effective_snapshot(ns, client);
    if (snap.has_value() && snap->version > known_version) {
        if (callback) {
            callback({PollStatus::Changed, std::move(snap), now_ms});
        }
        return PollStatus::Changed;
    }
    waiters_.push_back(Waiter{ns, client, known_version, now_ms + timeout_ms, std::move(callback)});
    return PollStatus::Pending;
}

std::size_t ConfigServer::advance_time(Ms now_ms) {
    std::vector<Waiter> remaining;
    std::vector<PollCallback> expired_cbs;
    remaining.reserve(waiters_.size());

    for (auto& w : waiters_) {
        if (w.deadline_ms <= now_ms) {
            if (w.callback) {
                expired_cbs.push_back(std::move(w.callback));
            }
        } else {
            remaining.push_back(std::move(w));
        }
    }
    waiters_ = std::move(remaining);

    const PollStatus st = available_ ? PollStatus::NotModified : PollStatus::ServerUnavailable;
    for (auto& cb : expired_cbs) {
        cb({st, std::nullopt, now_ms});
    }
    return expired_cbs.size();
}

void ConfigServer::set_available(bool available) {
    available_ = available;
}

Version ConfigServer::latest_version(const std::string& ns) const {
    auto it = namespaces_.find(ns);
    if (it == namespaces_.end()) {
        return 0;
    }
    return it->second.next_version;
}

std::vector<ConfigSnapshot> ConfigServer::history(const std::string& ns) const {
    auto it = namespaces_.find(ns);
    if (it == namespaces_.end()) {
        return {};
    }
    return it->second.releases;
}

void ConfigServer::notify_waiters(const std::string& ns, Ms now_ms) {
    if (!available_) {
        return;
    }
    std::vector<Waiter> remaining;
    std::vector<std::pair<PollCallback, PollResult>> ready;
    remaining.reserve(waiters_.size());

    for (auto& w : waiters_) {
        if (w.ns == ns) {
            auto snap = effective_snapshot(ns, w.client);
            if (snap.has_value() && snap->version > w.known_version) {
                if (w.callback) {
                    ready.emplace_back(std::move(w.callback),
                                       PollResult{PollStatus::Changed, std::move(snap), now_ms});
                }
                continue;
            }
        }
        remaining.push_back(std::move(w));
    }
    waiters_ = std::move(remaining);

    for (auto& [cb, res] : ready) {
        cb(res);
    }
}

}  // namespace archdesign
