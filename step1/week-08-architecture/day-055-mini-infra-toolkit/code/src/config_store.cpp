// config_store.cpp
//
// Day 55 ConfigStore 实现。

#include "config_store.hpp"

#include <utility>

namespace archdesign {

void ConfigStore::set_validator(ConfigStoreValidator validator) {
    std::lock_guard<std::mutex> lock(mu_);
    validator_ = std::move(validator);
}

void ConfigStore::watch(const std::string& key, ConfigWatchCallback cb) {
    std::lock_guard<std::mutex> lock(mu_);
    watchers_[key].push_back(std::move(cb));
}

bool ConfigStore::update(const ConfigPatch& patch, std::string* err_out) {
    std::vector<std::tuple<ConfigWatchCallback, std::string, std::string>> to_notify;
    {
        std::lock_guard<std::mutex> lock(mu_);
        ConfigPatch merged = values_;
        for (const auto& [k, v] : patch) {
            merged[k] = v;
        }
        if (validator_) {
            std::string err;
            if (!validator_(merged, err)) {
                if (err_out) *err_out = err;
                return false;
            }
        }
        for (const auto& [k, v] : patch) {
            auto it = values_.find(k);
            if (it == values_.end() || it->second != v) {
                auto wit = watchers_.find(k);
                if (wit != watchers_.end()) {
                    for (const auto& cb : wit->second) {
                        to_notify.emplace_back(cb, k, v);
                    }
                }
            }
        }
        values_ = std::move(merged);
        ++version_;
    }

    // 在锁外回调 watcher，避免重入死锁。
    for (const auto& [cb, k, v] : to_notify) {
        cb(k, v);
    }
    return true;
}

std::string ConfigStore::get_string(const std::string& key, const std::string& fallback) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = values_.find(key);
    return it == values_.end() ? fallback : it->second;
}

int ConfigStore::get_int(const std::string& key, int fallback) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = values_.find(key);
    if (it == values_.end()) return fallback;
    try {
        return std::stoi(it->second);
    } catch (...) {
        return fallback;
    }
}

bool ConfigStore::get_bool(const std::string& key, bool fallback) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = values_.find(key);
    if (it == values_.end()) return fallback;
    if (it->second == "true" || it->second == "1" || it->second == "yes") return true;
    if (it->second == "false" || it->second == "0" || it->second == "no") return false;
    return fallback;
}

std::uint64_t ConfigStore::version() const {
    std::lock_guard<std::mutex> lock(mu_);
    return version_;
}

ConfigPatch ConfigStore::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return values_;
}

}  // namespace archdesign
