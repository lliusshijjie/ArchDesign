// config_client.cpp
//
// Day 50 配置中心客户端实现。

#include "config_client.hpp"

#include <utility>

#include "config_server.hpp"

namespace archdesign {

ConfigClient::ConfigClient(std::string ns, ClientIdentity identity)
    : ns_(std::move(ns)), identity_(std::move(identity)) {}

void ConfigClient::set_validator(ConfigValidator validator) {
    validator_ = std::move(validator);
}

void ConfigClient::on_change(ChangeListener listener) {
    listeners_.push_back(std::move(listener));
}

bool ConfigClient::bootstrap(const ConfigServer& server, Ms now_ms, DiskSnapshot* disk_backup) {
    const PollResult res = server.pull(ns_, identity_, now_ms);
    if (res.status == PollStatus::Changed && res.snapshot.has_value()) {
        used_disk_fallback_ = false;
        if (apply_push(*res.snapshot, disk_backup)) {
            return true;
        }
    }
    if (disk_backup != nullptr && disk_backup->snapshot.has_value() &&
        disk_backup->snapshot->ns == ns_) {
        used_disk_fallback_ = true;
        return apply_push(*disk_backup->snapshot, nullptr);
    }
    return false;
}

bool ConfigClient::sync_from_server(const ConfigServer& server, Ms now_ms,
                                    DiskSnapshot* disk_backup) {
    const PollResult res = server.pull(ns_, identity_, now_ms);
    if (res.status != PollStatus::Changed || !res.snapshot.has_value()) {
        // 服务端不可用或无更新时保留内存缓存。
        return false;
    }
    return apply_push(*res.snapshot, disk_backup);
}

bool ConfigClient::apply_push(const ConfigSnapshot& snap, DiskSnapshot* disk_backup) {
    if (snap.ns != ns_) {
        last_error_ = "namespace mismatch: " + snap.ns;
        return false;
    }
    if (active_.has_value() && snap.version <= active_->version) {
        ++ignored_stale_count_;
        return false;
    }
    if (validator_) {
        std::string err;
        if (!validator_(snap.values, err)) {
            last_error_ = err.empty() ? "validation failed" : err;
            ++rejected_count_;
            return false;
        }
    }

    const ConfigMap prev = active_ ? active_->values : ConfigMap{};
    const auto diffs = compute_diff(prev, snap.values);
    active_ = snap;
    last_error_.clear();

    if (disk_backup != nullptr) {
        disk_backup->snapshot = snap;
    }
    for (const auto& listener : listeners_) {
        listener(diffs, *active_);
    }
    return true;
}

std::string ConfigClient::get(const std::string& key, const std::string& fallback) const {
    if (!active_.has_value()) {
        return fallback;
    }
    auto it = active_->values.find(key);
    return it == active_->values.end() ? fallback : it->second;
}

std::vector<KeyDiff> ConfigClient::compute_diff(const ConfigMap& old_map,
                                                const ConfigMap& new_map) {
    std::vector<KeyDiff> diffs;
    for (const auto& [k, new_val] : new_map) {
        auto it = old_map.find(k);
        if (it == old_map.end()) {
            diffs.push_back(KeyDiff{k, DiffKind::Added, "", new_val});
        } else if (it->second != new_val) {
            diffs.push_back(KeyDiff{k, DiffKind::Modified, it->second, new_val});
        }
    }
    for (const auto& [k, old_val] : old_map) {
        if (new_map.find(k) == new_map.end()) {
            diffs.push_back(KeyDiff{k, DiffKind::Removed, old_val, ""});
        }
    }
    return diffs;
}

}  // namespace archdesign
