// config_server.hpp
//
// Day 50 模拟配置中心服务端：命名空间隔离、不可变发布历史、单调递增回滚、
// 灰度发布与长轮询（304 超时/发布唤醒）。

#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class ConfigServer {
public:
    ConfigSnapshot publish(const std::string& ns, const ConfigMap& values, Ms now_ms);
    ConfigSnapshot rollback(const std::string& ns, Version target_version, Ms now_ms);

    ConfigSnapshot publish_canary(const std::string& ns, const ConfigMap& overlay,
                                  const CanaryRule& rule, Ms now_ms);
    ConfigSnapshot promote_canary(const std::string& ns, Ms now_ms);
    ConfigSnapshot abort_canary(const std::string& ns, Ms now_ms);

    PollResult pull(const std::string& ns, const ClientIdentity& client, Ms now_ms) const;
    PollStatus long_poll(const std::string& ns, const ClientIdentity& client,
                         Version known_version, Ms timeout_ms, Ms now_ms,
                         PollCallback callback);

    std::size_t advance_time(Ms now_ms);
    void set_available(bool available);
    bool is_available() const { return available_; }

    Version latest_version(const std::string& ns) const;
    std::vector<ConfigSnapshot> history(const std::string& ns) const;
    std::size_t pending_waiters() const { return waiters_.size(); }

private:
    struct CanaryState {
        ConfigSnapshot snapshot;
        CanaryRule rule;
    };

    struct NamespaceState {
        Version next_version = 0;
        std::vector<ConfigSnapshot> releases;
        std::optional<ConfigSnapshot> baseline;
        std::optional<CanaryState> canary;
    };

    struct Waiter {
        std::string ns;
        ClientIdentity client;
        Version known_version = 0;
        Ms deadline_ms = 0;
        PollCallback callback;
    };

    std::optional<ConfigSnapshot> effective_snapshot(const std::string& ns,
                                                     const ClientIdentity& client) const;
    void notify_waiters(const std::string& ns, Ms now_ms);

    bool available_ = true;
    std::map<std::string, NamespaceState> namespaces_;
    std::vector<Waiter> waiters_;
};

}  // namespace archdesign
