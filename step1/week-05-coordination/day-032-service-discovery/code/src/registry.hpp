// registry.hpp
//
// xDS 风格的版本化服务注册表：发布单调版本快照、订阅推送与控制面故障模拟。

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class ServiceRegistry {
public:
    using Watcher = std::function<void(const DiscoverySnapshot&)>;

    std::uint64_t publish(const std::string& service, std::vector<Endpoint> endpoints);
    void subscribe(const std::string& service, Watcher watcher);
    std::optional<DiscoverySnapshot> latest(const std::string& service) const;

    void set_available(bool available);
    bool available() const;

private:
    bool available_ = true;
    std::map<std::string, DiscoverySnapshot> snapshots_;
    std::map<std::string, std::vector<Watcher>> watchers_;
};

}  // namespace archdesign
