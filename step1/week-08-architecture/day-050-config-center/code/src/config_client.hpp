// config_client.hpp
//
// Day 50 配置中心客户端：内存缓存、本地磁盘快照兜底、校验拒绝保留 LKG、
// 忽略乱序旧版本推送与变更监听器。

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class ConfigServer;

using ConfigValidator = std::function<bool(const ConfigMap&, std::string&)>;
using ChangeListener =
    std::function<void(const std::vector<KeyDiff>&, const ConfigSnapshot&)>;

struct DiskSnapshot {
    std::optional<ConfigSnapshot> snapshot;
};

class ConfigClient {
public:
    ConfigClient(std::string ns, ClientIdentity identity);

    void set_validator(ConfigValidator validator);
    void on_change(ChangeListener listener);

    bool bootstrap(const ConfigServer& server, Ms now_ms, DiskSnapshot* disk_backup = nullptr);
    bool sync_from_server(const ConfigServer& server, Ms now_ms,
                          DiskSnapshot* disk_backup = nullptr);
    bool apply_push(const ConfigSnapshot& snap, DiskSnapshot* disk_backup = nullptr);

    bool has_active() const { return active_.has_value(); }
    const ConfigSnapshot& active() const { return active_.value(); }
    std::string get(const std::string& key, const std::string& fallback = "") const;
    Version current_version() const { return active_ ? active_->version : 0; }

    const std::string& ns() const { return ns_; }
    const ClientIdentity& identity() const { return identity_; }
    const std::string& last_error() const { return last_error_; }
    std::size_t rejected_count() const { return rejected_count_; }
    std::size_t ignored_stale_count() const { return ignored_stale_count_; }
    bool used_disk_fallback() const { return used_disk_fallback_; }

private:
    static std::vector<KeyDiff> compute_diff(const ConfigMap& old_map, const ConfigMap& new_map);

    std::string ns_;
    ClientIdentity identity_;
    ConfigValidator validator_;
    std::vector<ChangeListener> listeners_;
    std::optional<ConfigSnapshot> active_;
    std::string last_error_;
    std::size_t rejected_count_ = 0;
    std::size_t ignored_stale_count_ = 0;
    bool used_disk_fallback_ = false;
};

}  // namespace archdesign
