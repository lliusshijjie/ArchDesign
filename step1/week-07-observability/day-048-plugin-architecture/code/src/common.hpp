// common.hpp
//
// 插件架构（过滤器链、gRPC 拦截器、SPI、能力沙箱与燃料配额）最小类型。

#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>

namespace archdesign {

struct ApiVersion {
    int major = 1;
    int minor = 0;

    bool compatible_with(const ApiVersion& host) const {
        return major == host.major && minor <= host.minor;
    }
};

enum Capability : std::uint32_t {
    CapNone = 0,
    CapReadHeaders = 1u << 0,
    CapWriteHeaders = 1u << 1,
    CapReadBody = 1u << 2,
    CapWriteBody = 1u << 3,
    CapShortCircuit = 1u << 4,
    CapAll = 0xffffffffu
};

enum class FilterStatus {
    Continue,
    StopIteration
};

struct HttpRequest {
    std::string path;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct HttpResponse {
    int status = 200;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct PluginDescriptor {
    std::string name;
    ApiVersion api_version{1, 0};
    int priority = 100;  // 越小越先执行
    std::uint32_t capabilities = CapAll;
    bool fail_closed = false;
    std::uint64_t fuel_budget = 1000;
};

enum class TrapKind {
    PermissionDenied,
    OutOfFuel
};

class PluginTrap : public std::runtime_error {
public:
    PluginTrap(TrapKind kind, const std::string& msg) : std::runtime_error(msg), kind_(kind) {}
    TrapKind kind() const { return kind_; }

private:
    TrapKind kind_;
};

}  // namespace archdesign
