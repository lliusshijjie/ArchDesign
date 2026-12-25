// builtin_filters.hpp
//
// 内置示例过滤器：Auth、ResponseCache、HeaderRewrite 与 MetadataInterceptor。

#pragma once

#include <map>
#include <string>

#include "spi_registry.hpp"

namespace archdesign {

class AuthFilter : public HttpFilter {
public:
    explicit AuthFilter(std::string expected_token);
    FilterStatus on_request(FilterContext& ctx) override;
    FilterStatus on_response(FilterContext& ctx) override;

private:
    std::string expected_token_;
};

class ResponseCacheFilter : public HttpFilter {
public:
    FilterStatus on_request(FilterContext& ctx) override;
    FilterStatus on_response(FilterContext& ctx) override;

    int hits() const { return hits_; }
    int misses() const { return misses_; }

private:
    std::map<std::string, std::string> cache_;
    int hits_ = 0;
    int misses_ = 0;
};

class HeaderRewriteFilter : public HttpFilter {
public:
    HeaderRewriteFilter(std::string req_k, std::string req_v, std::string resp_k,
                        std::string resp_v);
    FilterStatus on_request(FilterContext& ctx) override;
    FilterStatus on_response(FilterContext& ctx) override;

private:
    std::string req_k_;
    std::string req_v_;
    std::string resp_k_;
    std::string resp_v_;
};

class MetadataInterceptorFilter : public HttpFilter {
public:
    MetadataInterceptorFilter(std::string meta_key, std::string meta_val, std::string resp_header);
    FilterStatus on_request(FilterContext& ctx) override;
    FilterStatus on_response(FilterContext& ctx) override;

private:
    std::string meta_key_;
    std::string meta_val_;
    std::string resp_header_;
};

}  // namespace archdesign
