#include "spi_registry.hpp"

#include <utility>

namespace archdesign {

FilterContext::FilterContext(HttpRequest& req, HttpResponse& resp,
                             std::map<std::string, std::string>& meta, std::uint32_t capabilities,
                             std::uint64_t fuel_budget)
    : req_(req), resp_(resp), meta_(meta), caps_(capabilities), fuel_remaining_(fuel_budget) {}

void FilterContext::consume_fuel(std::uint64_t cost) {
    if (cost > fuel_remaining_) {
        fuel_remaining_ = 0;
        throw PluginTrap(TrapKind::OutOfFuel, "plugin exceeded fuel budget");
    }
    fuel_remaining_ -= cost;
}

void FilterContext::require_cap(std::uint32_t cap, const char* op) const {
    if ((caps_ & cap) == 0) {
        throw PluginTrap(TrapKind::PermissionDenied, std::string("capability denied for ") + op);
    }
}

const std::string& FilterContext::path() const { return req_.path; }

std::string FilterContext::get_req_header(const std::string& key) {
    consume_fuel();
    require_cap(CapReadHeaders, "get_req_header");
    auto it = req_.headers.find(key);
    return it == req_.headers.end() ? "" : it->second;
}

void FilterContext::set_req_header(const std::string& key, const std::string& value) {
    consume_fuel();
    require_cap(CapWriteHeaders, "set_req_header");
    req_.headers[key] = value;
}

std::string FilterContext::get_req_body() {
    consume_fuel();
    require_cap(CapReadBody, "get_req_body");
    return req_.body;
}

void FilterContext::set_req_body(const std::string& body) {
    consume_fuel();
    require_cap(CapWriteBody, "set_req_body");
    req_.body = body;
}

std::string FilterContext::get_resp_header(const std::string& key) {
    consume_fuel();
    require_cap(CapReadHeaders, "get_resp_header");
    auto it = resp_.headers.find(key);
    return it == resp_.headers.end() ? "" : it->second;
}

void FilterContext::set_resp_header(const std::string& key, const std::string& value) {
    consume_fuel();
    require_cap(CapWriteHeaders, "set_resp_header");
    resp_.headers[key] = value;
}

std::string FilterContext::get_resp_body() {
    consume_fuel();
    require_cap(CapReadBody, "get_resp_body");
    return resp_.body;
}

void FilterContext::set_resp_body(const std::string& body) {
    consume_fuel();
    require_cap(CapWriteBody, "set_resp_body");
    resp_.body = body;
}

int FilterContext::resp_status() const { return resp_.status; }

void FilterContext::short_circuit(int status, const std::string& body) {
    consume_fuel();
    require_cap(CapShortCircuit, "short_circuit");
    resp_.status = status;
    resp_.body = body;
}

void FilterContext::set_metadata(const std::string& key, const std::string& value) {
    meta_[key] = value;
}

std::string FilterContext::get_metadata(const std::string& key) const {
    auto it = meta_.find(key);
    return it == meta_.end() ? "" : it->second;
}

SpiRegistry::SpiRegistry(ApiVersion host_version) : host_version_(host_version) {}

bool SpiRegistry::register_plugin(const PluginDescriptor& desc, Factory factory) {
    if (desc.name.empty() || !factory) return false;
    if (!desc.api_version.compatible_with(host_version_)) return false;
    if (entries_.count(desc.name) != 0) return false;
    entries_.emplace(desc.name, Entry{desc, std::move(factory)});
    return true;
}

std::unique_ptr<HttpFilter> SpiRegistry::create(const std::string& name) const {
    auto it = entries_.find(name);
    if (it == entries_.end()) return nullptr;
    return it->second.factory();
}

const PluginDescriptor* SpiRegistry::describe(const std::string& name) const {
    auto it = entries_.find(name);
    return it == entries_.end() ? nullptr : &it->second.desc;
}

std::vector<std::string> SpiRegistry::list_names() const {
    std::vector<std::string> names;
    for (const auto& [k, v] : entries_) names.push_back(k);
    return names;
}

}  // namespace archdesign
