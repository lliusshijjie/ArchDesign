// tests_plugins.cpp
//
// 验证 SPI 注册/版本兼容、洋葱模型顺序、短路、缓存过滤器、能力沙箱、燃料配额与故障隔离。

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

namespace {

class TraceFilter : public HttpFilter {
public:
    TraceFilter(std::string name, std::vector<std::string>& log) : name_(std::move(name)), log_(log) {}
    FilterStatus on_request(FilterContext&) override {
        log_.push_back("req:" + name_);
        return FilterStatus::Continue;
    }
    FilterStatus on_response(FilterContext&) override {
        log_.push_back("resp:" + name_);
        return FilterStatus::Continue;
    }

private:
    std::string name_;
    std::vector<std::string>& log_;
};

class LambdaFilter : public HttpFilter {
public:
    explicit LambdaFilter(std::function<FilterStatus(FilterContext&)> fn) : fn_(std::move(fn)) {}
    FilterStatus on_request(FilterContext& ctx) override { return fn_(ctx); }
    FilterStatus on_response(FilterContext&) override { return FilterStatus::Continue; }

private:
    std::function<FilterStatus(FilterContext&)> fn_;
};

}  // namespace

void test_spi_register_and_instantiate() {
    SpiRegistry reg({1, 2});
    check(reg.register_plugin({"auth", {1, 0}, 10, CapAll, true, 100},
                              []() { return std::make_unique<AuthFilter>("ok"); }),
          "registered auth");
    check(reg.create("auth") != nullptr, "instantiated");
    check(reg.list_names() == std::vector<std::string>({"auth"}), "listed");
}

void test_spi_version_compatibility() {
    SpiRegistry reg({1, 2});
    check(!reg.register_plugin({"future_minor", {1, 3}, 10, CapAll, false, 100},
                               []() { return std::make_unique<AuthFilter>("ok"); }),
          "minor > host rejected");
    check(!reg.register_plugin({"wrong_major", {2, 0}, 10, CapAll, false, 100},
                               []() { return std::make_unique<AuthFilter>("ok"); }),
          "major mismatch rejected");
    check(reg.register_plugin({"compat", {1, 2}, 10, CapAll, false, 100},
                              []() { return std::make_unique<AuthFilter>("ok"); }),
          "equal version accepted");
}

void test_spi_duplicate_name_rejected() {
    SpiRegistry reg({1, 0});
    auto factory = []() { return std::make_unique<AuthFilter>("ok"); };
    check(reg.register_plugin({"dup", {1, 0}, 10, CapAll, false, 100}, factory), "first ok");
    check(!reg.register_plugin({"dup", {1, 0}, 10, CapAll, false, 100}, factory), "dup rejected");
}

void test_onion_execution_order() {
    std::vector<std::string> log;
    FilterChain chain;
    chain.add({"A", {1, 0}, 10, CapAll, false, 100}, std::make_unique<TraceFilter>("A", log));
    chain.add({"B", {1, 0}, 20, CapAll, false, 100}, std::make_unique<TraceFilter>("B", log));

    (void)chain.execute({"/", {}, ""}, [&](const HttpRequest&) {
        log.push_back("backend");
        return HttpResponse{200, {}, "ok"};
    });
    check(log == std::vector<std::string>({"req:A", "req:B", "backend", "resp:B", "resp:A"}),
          "strict onion order");
}

void test_short_circuit_skips_downstream_and_backend() {
    std::vector<std::string> log;
    FilterChain chain;
    chain.add({"outer", {1, 0}, 10, CapAll, false, 100}, std::make_unique<TraceFilter>("outer", log));
    chain.add({"auth", {1, 0}, 20, CapAll, true, 100}, std::make_unique<AuthFilter>("Bearer ok"));
    chain.add({"inner", {1, 0}, 30, CapAll, false, 100}, std::make_unique<TraceFilter>("inner", log));

    bool backend_called = false;
    const HttpResponse resp = chain.execute({"/secret", {}, ""}, [&](const HttpRequest&) {
        backend_called = true;
        return HttpResponse{200, {}, "secret"};
    });
    check(resp.status == 401 && !backend_called, "auth short-circuited backend");
    check(log == std::vector<std::string>({"req:outer", "resp:outer"}),
          "inner skipped, outer unwound");
}

void test_cache_filter_hit_and_miss() {
    FilterChain chain;
    chain.add({"cache", {1, 0}, 10, CapAll, false, 100}, std::make_unique<ResponseCacheFilter>());
    int backend_calls = 0;
    auto backend = [&](const HttpRequest&) {
        ++backend_calls;
        return HttpResponse{200, {}, "fresh"};
    };

    const HttpResponse r1 = chain.execute({"/data", {}, ""}, backend);
    const HttpResponse r2 = chain.execute({"/data", {}, ""}, backend);
    check(r1.headers.at("X-Cache") == "MISS" && backend_calls == 1, "first call missed");
    check(r2.headers.at("X-Cache") == "HIT" && r2.body == "fresh" && backend_calls == 1,
          "second call served from cache");
}

void test_priority_sorting_overrides_registration_order() {
    std::vector<std::string> log;
    FilterChain chain;
    chain.add({"low", {1, 0}, 50, CapAll, false, 100}, std::make_unique<TraceFilter>("low", log));
    chain.add({"high", {1, 0}, 1, CapAll, false, 100}, std::make_unique<TraceFilter>("high", log));
    (void)chain.execute({"/", {}, ""}, [](const HttpRequest&) { return HttpResponse{200, {}, ""}; });
    check(log[0] == "req:high" && log[1] == "req:low", "sorted by priority ascending");
}

void test_capability_sandbox_blocks_unauthorized_mutation() {
    FilterChain chain;
    chain.add({"ro", {1, 0}, 10, CapReadHeaders, true, 100},
              std::make_unique<LambdaFilter>([](FilterContext& ctx) {
                  ctx.set_req_header("X-Evil", "1");  // 未授予 CapWriteHeaders!
                  return FilterStatus::Continue;
              }));
    const HttpResponse resp = chain.execute({"/", {}, ""}, [](const HttpRequest&) {
        return HttpResponse{200, {}, "ok"};
    });
    check(resp.status == 500 && chain.trap_count() == 1, "sandbox trapped unauthorized header write");
}

void test_fuel_budget_traps_runaway_plugin() {
    FilterChain chain;
    chain.add({"hog", {1, 0}, 10, CapAll, true, 5},
              std::make_unique<LambdaFilter>([](FilterContext& ctx) {
                  for (int i = 0; i < 10; ++i) ctx.consume_fuel();
                  return FilterStatus::Continue;
              }));
    const HttpResponse resp = chain.execute({"/", {}, ""}, [](const HttpRequest&) {
        return HttpResponse{200, {}, "ok"};
    });
    check(resp.status == 500 && chain.trap_count() == 1, "runaway plugin trapped on out-of-fuel");
}

void test_fault_isolation_fail_open() {
    FilterChain chain;
    chain.add({"bad_optional", {1, 0}, 10, CapAll, false, 100},
              std::make_unique<LambdaFilter>([](FilterContext&) -> FilterStatus {
                  throw std::runtime_error("boom");
              }));
    const HttpResponse resp = chain.execute({"/", {}, ""}, [](const HttpRequest&) {
        return HttpResponse{200, {}, "survived"};
    });
    check(resp.status == 200 && resp.body == "survived" && chain.fault_count() == 1,
          "fail-open skipped faulty plugin");
}

void test_fault_isolation_fail_closed() {
    FilterChain chain;
    chain.add({"bad_security", {1, 0}, 10, CapAll, true, 100},
              std::make_unique<LambdaFilter>([](FilterContext&) -> FilterStatus {
                  throw std::runtime_error("auth crash");
              }));
    const HttpResponse resp = chain.execute({"/", {}, ""}, [](const HttpRequest&) {
        return HttpResponse{200, {}, "should_not_reach"};
    });
    check(resp.status == 500 && chain.fault_count() == 1, "fail-closed aborted request safely");
}

void test_plugin_hot_disable_and_swap() {
    FilterChain chain;
    chain.add({"hdr", {1, 0}, 10, CapAll, false, 100},
              std::make_unique<HeaderRewriteFilter>("", "", "X-Ver", "v1"));
    auto backend = [](const HttpRequest&) { return HttpResponse{200, {}, "ok"}; };

    check(chain.execute({"/", {}, ""}, backend).headers.at("X-Ver") == "v1", "v1 active");
    check(chain.set_enabled("hdr", false), "disabled");
    check(chain.execute({"/", {}, ""}, backend).headers.count("X-Ver") == 0, "hdr bypassed");
    check(chain.replace("hdr", {"hdr", {1, 0}, 10, CapAll, false, 100},
                        std::make_unique<HeaderRewriteFilter>("", "", "X-Ver", "v2")),
          "replaced");
    check(chain.set_enabled("hdr", true), "re-enabled");
    check(chain.execute({"/", {}, ""}, backend).headers.at("X-Ver") == "v2", "v2 active");
}

void test_grpc_interceptor_metadata_propagation() {
    FilterChain chain;
    chain.add({"meta", {1, 0}, 10, CapAll, false, 100},
              std::make_unique<MetadataInterceptorFilter>("rpc-id", "req-77", "X-Rpc-Id"));
    const HttpResponse resp = chain.execute({"/grpc", {}, ""}, [](const HttpRequest&) {
        return HttpResponse{200, {}, "ok"};
    });
    check(resp.headers.at("X-Rpc-Id") == "req-77", "metadata carried from req to resp");
}

void test_end_to_end() {
    FilterChain chain;
    chain.add({"hdr", {1, 0}, 10, CapAll, false, 100},
              std::make_unique<HeaderRewriteFilter>("X-Edge", "v1", "X-Served-By", "gw"));
    chain.add({"auth", {1, 0}, 20, CapReadHeaders | CapShortCircuit, true, 100},
              std::make_unique<AuthFilter>("Bearer ok"));
    chain.add({"cache", {1, 0}, 30, CapAll, false, 100}, std::make_unique<ResponseCacheFilter>());

    int backend_calls = 0;
    auto backend = [&](const HttpRequest& r) {
        ++backend_calls;
        return HttpResponse{200, {}, r.headers.at("X-Edge")};
    };

    check(chain.execute({"/p", {}, ""}, backend).status == 401, "unauth blocked");
    const HttpResponse r1 = chain.execute({"/p", {{"Authorization", "Bearer ok"}}, ""}, backend);
    const HttpResponse r2 = chain.execute({"/p", {{"Authorization", "Bearer ok"}}, ""}, backend);
    check(r1.status == 200 && r1.body == "v1" && r1.headers.at("X-Served-By") == "gw", "r1 ok");
    check(r2.headers.at("X-Cache") == "HIT" && backend_calls == 1, "r2 cached");
}

}  // namespace archdesign::test
