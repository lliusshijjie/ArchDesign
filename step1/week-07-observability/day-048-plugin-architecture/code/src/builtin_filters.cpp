#include "builtin_filters.hpp"

#include <utility>

namespace archdesign {

AuthFilter::AuthFilter(std::string expected_token) : expected_token_(std::move(expected_token)) {}

FilterStatus AuthFilter::on_request(FilterContext& ctx) {
    if (ctx.get_req_header("Authorization") != expected_token_) {
        ctx.short_circuit(401, "unauthorized");
        return FilterStatus::StopIteration;
    }
    return FilterStatus::Continue;
}

FilterStatus AuthFilter::on_response(FilterContext&) { return FilterStatus::Continue; }

FilterStatus ResponseCacheFilter::on_request(FilterContext& ctx) {
    auto it = cache_.find(ctx.path());
    if (it != cache_.end()) {
        ++hits_;
        ctx.short_circuit(200, it->second);
        ctx.set_resp_header("X-Cache", "HIT");
        return FilterStatus::StopIteration;
    }
    ++misses_;
    return FilterStatus::Continue;
}

FilterStatus ResponseCacheFilter::on_response(FilterContext& ctx) {
    if (ctx.resp_status() == 200) {
        cache_[ctx.path()] = ctx.get_resp_body();
        ctx.set_resp_header("X-Cache", "MISS");
    }
    return FilterStatus::Continue;
}

HeaderRewriteFilter::HeaderRewriteFilter(std::string req_k, std::string req_v, std::string resp_k,
                                         std::string resp_v)
    : req_k_(std::move(req_k)),
      req_v_(std::move(req_v)),
      resp_k_(std::move(resp_k)),
      resp_v_(std::move(resp_v)) {}

FilterStatus HeaderRewriteFilter::on_request(FilterContext& ctx) {
    if (!req_k_.empty()) ctx.set_req_header(req_k_, req_v_);
    return FilterStatus::Continue;
}

FilterStatus HeaderRewriteFilter::on_response(FilterContext& ctx) {
    if (!resp_k_.empty()) ctx.set_resp_header(resp_k_, resp_v_);
    return FilterStatus::Continue;
}

MetadataInterceptorFilter::MetadataInterceptorFilter(std::string meta_key, std::string meta_val,
                                                     std::string resp_header)
    : meta_key_(std::move(meta_key)),
      meta_val_(std::move(meta_val)),
      resp_header_(std::move(resp_header)) {}

FilterStatus MetadataInterceptorFilter::on_request(FilterContext& ctx) {
    ctx.set_metadata(meta_key_, meta_val_);
    return FilterStatus::Continue;
}

FilterStatus MetadataInterceptorFilter::on_response(FilterContext& ctx) {
    ctx.set_resp_header(resp_header_, ctx.get_metadata(meta_key_));
    return FilterStatus::Continue;
}

}  // namespace archdesign
