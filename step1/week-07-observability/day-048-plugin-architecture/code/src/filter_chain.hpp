// filter_chain.hpp
//
// 洋葱模型过滤器链：priority 排序、短路反向展开、fail-open/fail-closed 隔离、热禁用/替换。

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "common.hpp"
#include "spi_registry.hpp"

namespace archdesign {

class FilterChain {
public:
    using BackendFn = std::function<HttpResponse(const HttpRequest&)>;

    void add(PluginDescriptor desc, std::unique_ptr<HttpFilter> filter);
    bool set_enabled(const std::string& name, bool enabled);
    bool replace(const std::string& name, PluginDescriptor desc,
                 std::unique_ptr<HttpFilter> filter);

    HttpResponse execute(HttpRequest req, const BackendFn& backend);

    std::uint64_t fault_count() const;
    std::uint64_t trap_count() const;
    std::size_t size() const;

private:
    struct Node {
        PluginDescriptor desc;
        std::unique_ptr<HttpFilter> filter;
        bool enabled = true;
    };

    void sort_nodes();

    std::vector<Node> nodes_;
    std::uint64_t fault_count_ = 0;
    std::uint64_t trap_count_ = 0;
};

}  // namespace archdesign
