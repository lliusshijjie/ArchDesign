// tests_toolkit.cpp
//
// Day 55 迷你基础设施工具箱 14 项单元测试。

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

void test_executor_runs_concurrent_tasks() {
    Executor exec(4, 128);
    std::atomic<int> sum{0};
    for (int i = 1; i <= 100; ++i) {
        check(exec.submit([&, i]() { sum.fetch_add(i); }), "task submitted");
    }
    exec.shutdown();
    check(sum.load() == 5050, "all 100 concurrent tasks executed");
    check(exec.completed_count() == 100, "completed count accurate");
}

void test_executor_bounded_queue_reject() {
    Executor exec(1, 2, RejectPolicy::Reject);
    std::atomic<bool> release{false};
    std::atomic<bool> started{false};
    exec.submit([&]() {
        started.store(true);
        while (!release.load()) std::this_thread::yield();
    });
    while (!started.load()) std::this_thread::yield();

    check(exec.submit([]() {}), "queue slot 1");
    check(exec.submit([]() {}), "queue slot 2");
    check(!exec.submit([]() {}), "overflow rejected");
    check(exec.rejected_count() == 1, "rejected count=1");
    release.store(true);
    exec.shutdown();
}

void test_executor_caller_runs_backpressure() {
    Executor exec(1, 1, RejectPolicy::CallerRuns);
    std::atomic<bool> release{false};
    std::atomic<bool> started{false};
    exec.submit([&]() {
        started.store(true);
        while (!release.load()) std::this_thread::yield();
    });
    while (!started.load()) std::this_thread::yield();

    check(exec.submit([]() {}), "queue slot 1");
    const auto caller_id = std::this_thread::get_id();
    std::thread::id ran_on{};
    check(exec.submit([&]() { ran_on = std::this_thread::get_id(); }), "caller runs accepted");
    check(ran_on == caller_id && exec.caller_runs_count() == 1,
          "overflow executed on caller thread");
    release.store(true);
    exec.shutdown();
}

void test_executor_graceful_drain_shutdown() {
    Executor exec(2, 64);
    std::atomic<int> done{0};
    for (int i = 0; i < 40; ++i) {
        exec.submit([&]() {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
            done.fetch_add(1);
        });
    }
    exec.shutdown();
    check(done.load() == 40, "all queued tasks drained before shutdown finished");
    check(!exec.submit([]() {}), "submits after shutdown rejected");
}

void test_timer_one_shot_and_ordering() {
    TimerService timers;
    std::vector<int> order;
    timers.schedule_after(30, [&]() { order.push_back(3); });
    timers.schedule_after(10, [&]() { order.push_back(1); });
    timers.schedule_after(20, [&]() { order.push_back(2); });

    check(timers.advance_to(15) == 1, "one timer fired by 15ms");
    check(timers.advance_to(50) == 2, "two more timers fired by 50ms");
    check(order.size() == 3 && order[0] == 1 && order[1] == 2 && order[2] == 3,
          "timers fired in ascending deadline order");
}

void test_timer_cancel_prevents_execution() {
    TimerService timers;
    bool fired = false;
    TimerId id = timers.schedule_after(20, [&]() { fired = true; });
    check(timers.cancel(id), "cancel returns true");
    check(!timers.cancel(id), "double cancel returns false");
    check(timers.advance_to(100) == 0 && !fired, "cancelled timer did not run");
}

void test_timer_periodic_and_cancel() {
    TimerService timers;
    int ticks = 0;
    TimerId id = timers.schedule_every(10, [&]() { ++ticks; });
    check(timers.advance_to(35) == 3 && ticks == 3, "periodic timer ticked 3 times");
    check(timers.cancel(id), "periodic timer cancelled");
    check(timers.advance_to(100) == 0 && ticks == 3, "no ticks after cancel");
}

void test_config_typed_get_and_watch() {
    ConfigStore cfg;
    std::string watched_val;
    cfg.watch("max_conn", [&](const std::string&, const std::string& v) { watched_val = v; });

    check(cfg.update({{"host", "127.0.0.1"}, {"max_conn", "64"}, {"tls", "true"}}),
          "initial update succeeds");
    check(cfg.version() == 1, "version bumped");
    check(cfg.get_string("host") == "127.0.0.1", "string read");
    check(cfg.get_int("max_conn") == 64, "int read");
    check(cfg.get_bool("tls") == true, "bool read");
    check(watched_val == "64", "watcher fired");
}

void test_config_validation_rejects_bad_update() {
    ConfigStore cfg;
    cfg.set_validator([](const ConfigPatch& p, std::string& err) {
        auto it = p.find("port");
        if (it != p.end() && std::stoi(it->second) <= 0) {
            err = "port must be positive";
            return false;
        }
        return true;
    });
    check(cfg.update({{"port", "8080"}}), "valid update accepted");
    std::string err;
    check(!cfg.update({{"port", "-1"}}, &err), "invalid update rejected");
    check(cfg.get_int("port") == 8080 && cfg.version() == 1 && !err.empty(),
          "previous config and version preserved");
}

void test_observability_json_log_and_metrics() {
    InfraObservability obs;
    obs.log(LogLevel::Info, "auth ok", {{"user", "alice"}, {"api_token", "super-secret"}});
    auto logs = obs.logs();
    check(logs.size() == 1, "one log recorded");
    check(logs[0].find("super-secret") == std::string::npos, "secret redacted");
    check(logs[0].find("[REDACTED]") != std::string::npos, "redaction marker present");

    obs.inc_counter("http_requests_total", 5);
    obs.set_gauge("active_conns", 12.0);
    obs.observe_latency_ms("http_latency_ms", 4.5);
    std::string text = obs.scrape();
    check(text.find("http_requests_total 5") != std::string::npos, "counter scraped");
    check(text.find("active_conns 12") != std::string::npos, "gauge scraped");
    check(text.find("http_latency_ms_count 1") != std::string::npos, "latency scraped");
}

void test_app_submit_records_red_metrics() {
    MiniInfraApp app("orders", 2, 32);
    app.start();
    app.submit_work("ok", []() {});
    app.submit_work("boom", []() { throw std::runtime_error("db down"); });
    app.shutdown();

    check(app.obs().counter_value("work_requests_total") == 2, "requests=2");
    check(app.obs().counter_value("work_completed_total") == 1, "completed=1");
    check(app.obs().counter_value("work_errors_total") == 1, "errors=1");
}

void test_app_hot_reloads_log_level() {
    MiniInfraApp app("billing", 2, 16);
    app.start();
    app.obs().log(LogLevel::Debug, "hidden");
    const std::size_t before = app.obs().logs().size();

    check(app.reload_config({{"log_level", "debug"}}), "reload debug level");
    app.obs().log(LogLevel::Debug, "visible");
    check(app.obs().logs().size() >= before + 2, "debug log emitted after hot reload");
    app.shutdown();
}

void test_app_shutdown_drains_and_runs_lifo_hooks() {
    MiniInfraApp app("gateway", 2, 32);
    app.start();
    std::vector<int> order;
    app.on_shutdown([&]() { order.push_back(1); });
    app.on_shutdown([&]() { order.push_back(2); });
    app.on_shutdown([&]() { order.push_back(3); });

    std::atomic<int> done{0};
    for (int i = 0; i < 10; ++i) {
        app.submit_work("drain", [&]() { done.fetch_add(1); });
    }
    app.shutdown();
    check(done.load() == 10, "work drained on shutdown");
    check(order.size() == 3 && order[0] == 3 && order[1] == 2 && order[2] == 1,
          "shutdown hooks ran in LIFO order");
    check(app.state() == AppState::Stopped, "state transitioned to Stopped");
}

void test_end_to_end() {
    MiniInfraApp app("mini-edge", 4, 64, RejectPolicy::CallerRuns);
    app.start();
    std::atomic<int> heartbeats{0};
    app.schedule_periodic(100, [&]() {
        app.submit_work("heartbeat", [&]() { heartbeats.fetch_add(1); });
    });
    app.timers().advance_to(350);
    app.shutdown();

    check(heartbeats.load() == 3, "3 periodic heartbeats executed through executor");
    check(app.obs().counter_value("work_completed_total") == 3, "all heartbeats counted");
    check(app.obs().gauge_value("app_ready") == 0.0, "readiness dropped on shutdown");
}

}  // namespace archdesign::test
