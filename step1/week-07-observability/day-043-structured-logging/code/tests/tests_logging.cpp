// tests_logging.cpp
//
// 验证 JSON 转义防注入、级别过滤、RAII 上下文、异步快照传播、PII 脱敏与突发采样。

#include "test_support.hpp"

namespace archdesign::test {

void test_json_basic_types() {
    LogEvent ev;
    ev.timestamp_ms = 1234;
    ev.level = LogLevel::Info;
    ev.logger = "api";
    ev.message = "ok";
    ev.fields = {{"count", std::int64_t{42}}, {"ratio", 0.5}, {"cached", true}, {"k", std::string("v")}};
    const std::string line = format_json_line(ev);
    check(line.find("\"count\":42") != std::string::npos, "int field");
    check(line.find("\"ratio\":0.5") != std::string::npos, "double field");
    check(line.find("\"cached\":true") != std::string::npos, "bool field");
    check(line.find("\"k\":\"v\"") != std::string::npos, "string field");
}

void test_json_escapes_log_injection() {
    const std::string evil = "ok\n{\"level\":\"FATAL\",\"msg\":\"fake\"}\\t\"";
    const std::string escaped = escape_json_string(evil);
    check(escaped.find('\n') == std::string::npos, "newline escaped");
    check(escaped.find("\\n") != std::string::npos, "literal \\n present");
    check(escaped.find("\\\"") != std::string::npos, "quote escaped");
}

void test_level_filtering() {
    LogContext ctx;
    StructuredLogger logger("svc", LogLevel::Warn, ctx);
    check(!logger.log(LogLevel::Debug, "dbg", {}, 0), "debug dropped");
    check(!logger.log(LogLevel::Info, "inf", {}, 1), "info dropped");
    check(logger.log(LogLevel::Warn, "wrn", {}, 2), "warn emitted");
    check(logger.metrics().dropped_level == 2, "dropped_level accurate");
}

void test_context_raii_scope_and_override() {
    LogContext ctx;
    {
        LogContext::ScopeGuard g1(ctx, "req_id", std::string("r1"));
        check(std::get<std::string>(ctx.fields().at("req_id")) == "r1", "outer req_id");
        {
            LogContext::ScopeGuard g2(ctx, "req_id", std::string("r2"));
            check(std::get<std::string>(ctx.fields().at("req_id")) == "r2", "overridden req_id");
        }
        check(std::get<std::string>(ctx.fields().at("req_id")) == "r1", "restored outer req_id");
    }
    check(ctx.fields().empty(), "scope cleaned up");
}

void test_context_snapshot_async_propagation() {
    LogContext ctx;
    ctx.set_trace("trace-abc", "span-1");
    ContextSnapshot snap;
    {
        LogContext::ScopeGuard g(ctx, "tenant", std::string("acme"));
        snap = ctx.capture();
    }
    LogContext worker_ctx;
    {
        LogContext::RestoreGuard rg(worker_ctx, snap);
        check(worker_ctx.trace_id() == "trace-abc", "trace propagated");
        check(std::get<std::string>(worker_ctx.fields().at("tenant")) == "acme",
              "tenant propagated");
    }
    check(worker_ctx.trace_id().empty() && worker_ctx.fields().empty(), "worker ctx restored");
}

void test_redactor_sensitive_keys() {
    Redactor red;
    LogEvent ev;
    ev.fields = {{"password", std::string("hunter2")},
                 {"X-API_KEY", std::string("sk-123")},
                 {"safe", std::string("hello")}};
    const std::uint64_t n = red.redact_event(ev);
    check(n == 2, "2 sensitive keys redacted");
    check(std::get<std::string>(ev.fields[0].value) == "[REDACTED]", "password masked");
    check(std::get<std::string>(ev.fields[1].value) == "[REDACTED]", "api_key masked");
    check(std::get<std::string>(ev.fields[2].value) == "hello", "safe field untouched");
}

void test_redactor_email_and_phone_patterns() {
    Redactor red;
    std::uint64_t count = 0;
    const std::string out =
        red.scrub_text("contact alice@example.com or 13812345678 with Bearer abc.def", count);
    check(out.find("a***@example.com") != std::string::npos, "email masked");
    check(out.find("138****5678") != std::string::npos, "phone masked");
    check(out.find("Bearer [REDACTED]") != std::string::npos, "bearer token masked");
    check(count == 3, "3 patterns scrubbed");
}

void test_redactor_card_and_truncation() {
    Redactor red(32);
    std::uint64_t count = 0;
    const std::string card = red.scrub_text("card=4111-2222-3333-4444", count);
    check(card == "card=****-****-****-4444" && count == 1, "card masked");

    const std::string big(100, 'x');
    const std::string trunc = red.scrub_text(big, count);
    check(trunc.find("...[truncated]") != std::string::npos, "long value truncated");
}

void test_sampler_burst_and_thereafter() {
    SamplerConfig cfg{1000, 3, 5, LogLevel::Error};
    BurstSampler sampler(cfg);
    int kept = 0;
    for (int i = 0; i < 13; ++i) {
        if (sampler.should_log(LogLevel::Info, "evt", 0)) ++kept;
    }
    // 3 burst + 2 thereafter (at #8 and #13) = 5
    check(kept == 5, "burst=3 thereafter=5 kept 5 of 13");
}

void test_sampler_window_reset() {
    SamplerConfig cfg{1000, 2, 100, LogLevel::Error};
    BurstSampler sampler(cfg);
    check(sampler.should_log(LogLevel::Info, "k", 0), "1");
    check(sampler.should_log(LogLevel::Info, "k", 100), "2");
    check(!sampler.should_log(LogLevel::Info, "k", 200), "3 dropped");
    check(sampler.should_log(LogLevel::Info, "k", 1000), "new window resets burst");
}

void test_sampler_per_key_isolation() {
    SamplerConfig cfg{1000, 1, 100, LogLevel::Error};
    BurstSampler sampler(cfg);
    check(sampler.should_log(LogLevel::Info, "a", 0), "a burst");
    check(!sampler.should_log(LogLevel::Info, "a", 1), "a sampled");
    check(sampler.should_log(LogLevel::Info, "b", 2), "b unaffected by a");
}

void test_sampler_never_drops_errors() {
    SamplerConfig cfg{1000, 0, 0, LogLevel::Error};
    BurstSampler sampler(cfg);
    for (int i = 0; i < 20; ++i) {
        check(sampler.should_log(LogLevel::Error, "boom", 0), "errors never dropped");
    }
}

void test_metrics_accuracy() {
    LogContext ctx;
    SamplerConfig sc{1000, 2, 100, LogLevel::Error};
    StructuredLogger logger("svc", LogLevel::Info, ctx, sc);
    (void)logger.log(LogLevel::Debug, "d", {}, 0);
    (void)logger.log(LogLevel::Info, "i", {}, 0);
    (void)logger.log(LogLevel::Info, "i", {}, 1);
    (void)logger.log(LogLevel::Info, "i", {}, 2);
    (void)logger.log(LogLevel::Error, "e", {{"password", std::string("123")}}, 3);
    check(logger.metrics().emitted == 3, "2 info + 1 error");
    check(logger.metrics().dropped_level == 1, "1 debug dropped");
    check(logger.metrics().dropped_sampled == 1, "1 info sampled out");
    check(logger.metrics().redactions == 1, "1 redaction");
}

void test_end_to_end() {
    LogContext ctx;
    LogContext::TraceGuard tg(ctx, "0123456789abcdef0123456789abcdef", "0123456789abcdef");
    LogContext::ScopeGuard sg(ctx, "user_id", std::int64_t{99});
    StructuredLogger logger("checkout", LogLevel::Info, ctx);

    check(logger.log(LogLevel::Info, "paid by alice@corp.com",
                     {{"token", std::string("secret-tok")}}, 100),
          "logged");
    const std::string& json = logger.lines().front();
    check(json.find("\"trace_id\":\"0123456789abcdef0123456789abcdef\"") != std::string::npos,
          "trace_id included");
    check(json.find("a***@corp.com") != std::string::npos, "email scrubbed");
    check(json.find("secret-tok") == std::string::npos, "secret token never leaked");
}

}  // namespace archdesign::test
