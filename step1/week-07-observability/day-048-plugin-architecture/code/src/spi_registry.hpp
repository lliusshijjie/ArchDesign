// spi_registry.hpp
//
// 沙箱化 FilterContext、HttpFilter SPI 接口与版本化 SpiRegistry。

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class FilterContext {
public:
    FilterContext(HttpRequest& req, HttpResponse& resp, std::map<std::string, std::string>& meta,
                  std::uint32_t capabilities, std::uint64_t fuel_budget);

    void consume_fuel(std::uint64_t cost = 1);

    const std::string& path() const;
    std::string get_req_header(const std::string& key);
    void set_req_header(const std::string& key, const std::string& value);
    std::string get_req_body();
    void set_req_body(const std::string& body);

    std::string get_resp_header(const std::string& key);
    void set_resp_header(const std::string& key, const std::string& value);
    std::string get_resp_body();
    void set_resp_body(const std::string& body);
    int resp_status() const;

    void short_circuit(int status, const std::string& body);
    void set_metadata(const std::string& key, const std::string& value);
    std::string get_metadata(const std::string& key) const;

private:
    void require_cap(std::uint32_t cap, const char* op) const;

    HttpRequest& req_;
    HttpResponse& resp_;
    std::map<std::string, std::string>& meta_;
    std::uint32_t caps_;
    std::uint64_t fuel_remaining_;
};

class HttpFilter {
public:
    virtual ~HttpFilter() = default;
    virtual FilterStatus on_request(FilterContext& ctx) = 0;
    virtual FilterStatus on_response(FilterContext& ctx) = 0;
};

class SpiRegistry {
public:
    using Factory = std::function<std::unique_ptr<HttpFilter>()>;

    explicit SpiRegistry(ApiVersion host_version = {1, 0});

    bool register_plugin(const PluginDescriptor& desc, Factory factory);
    std::unique_ptr<HttpFilter> create(const std::string& name) const;
    const PluginDescriptor* describe(const std::string& name) const;
    std::vector<std::string> list_names() const;

private:
    struct Entry {
        PluginDescriptor desc;
        Factory factory;
    };

    ApiVersion host_version_;
    std::map<std::string, Entry> entries_;
};

}  // namespace archdesign
