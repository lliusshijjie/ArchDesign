// tests_shutdown.cpp
//
// 验证 K8s 探针分离、PreStop 过渡期、keep-alive 连接关闭、快速退出、超时中止与 LIFO 清理钩子。

#include <stdexcept>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_probes_starting_to_running() {
    ShutdownCoordinator sc;
    check(sc.liveness_ok() && !sc.readiness_ok(), "starting: alive but not ready");
    const ConnId c = sc.open_connection();
    check(sc.accept_request(c, 0).status == AcceptStatus::RejectedNotReady, "rejects before ready");
    sc.mark_ready();
    check(sc.liveness_ok() && sc.readiness_ok(), "running: alive and ready");
}

void test_sigterm_flips_readiness_keeps_liveness() {
    ShutdownCoordinator sc({1000, 5000});
    sc.mark_ready();
    sc.begin_shutdown(0);
    check(!sc.readiness_ok(), "readiness immediately flipped false on SIGTERM");
    check(sc.liveness_ok(), "liveness stays true during drain");
    check(sc.state() == LifecycleState::PreStopWait, "entered PreStopWait");
}

void test_prestop_accepts_stale_routed_traffic() {
    ShutdownCoordinator sc({1000, 5000});
    sc.mark_ready();
    const ConnId c = sc.open_connection();
    sc.begin_shutdown(0);
    const AcceptResult ar = sc.accept_request(c, 500);
    check(ar.status == AcceptStatus::Accepted && ar.send_connection_close,
          "PreStopWait serves stale LB traffic with Connection: close");
}

void test_draining_rejects_new_connections() {
    ShutdownCoordinator sc({0, 5000});
    sc.mark_ready();
    const ConnId active_c = sc.open_connection();
    const AcceptResult active = sc.accept_request(active_c, 0);
    check(active.status == AcceptStatus::Accepted, "active req accepted");

    sc.begin_shutdown(10);
    check(sc.state() == LifecycleState::Draining, "entered Draining");
    const ConnId new_c = sc.open_connection();
    check(sc.accept_request(new_c, 20).status == AcceptStatus::RejectedDraining,
          "new request rejected while draining");
}

void test_idle_keepalive_closed_immediately() {
    ShutdownCoordinator sc({0, 5000});
    sc.mark_ready();
    const ConnId idle_c = sc.open_connection(true);
    const ConnId busy_c = sc.open_connection(true);
    (void)sc.accept_request(busy_c, 0);

    sc.begin_shutdown(10);
    check(sc.drainer().is_connection_closed(idle_c), "idle keep-alive closed immediately");
    check(!sc.drainer().is_connection_closed(busy_c), "busy keep-alive stays open for response");
    check(sc.metrics().idle_conns_closed == 1, "idle close counted");
}

void test_active_keepalive_closes_after_response() {
    ShutdownCoordinator sc({0, 5000});
    sc.mark_ready();
    const ConnId c = sc.open_connection(true);
    const AcceptResult ar = sc.accept_request(c, 0);
    sc.begin_shutdown(10);
    check(!sc.drainer().is_connection_closed(c), "still open before response finishes");
    check(sc.complete_request(ar.req_id, 20), "completed");
    check(sc.drainer().is_connection_closed(c), "closed right after response");
}

void test_fast_exit_when_drained_early() {
    ShutdownCoordinator sc({0, 10'000});
    sc.mark_ready();
    const ConnId c = sc.open_connection();
    const AcceptResult ar = sc.accept_request(c, 0);
    sc.begin_shutdown(10);
    check(sc.state() == LifecycleState::Draining, "draining");
    check(sc.complete_request(ar.req_id, 50), "finished at 50ms << 10s deadline");
    check(sc.state() == LifecycleState::Stopped, "exited immediately once drained");
}

void test_deadline_cancels_stragglers() {
    ShutdownCoordinator sc({0, 1000});
    sc.mark_ready();
    const ConnId c = sc.open_connection();
    const AcceptResult ar = sc.accept_request(c, 0);
    sc.begin_shutdown(100);
    sc.advance_time(500);
    check(sc.state() == LifecycleState::Draining, "still waiting before deadline");
    sc.advance_time(1100);
    check(sc.state() == LifecycleState::Stopped, "stopped at deadline");
    check(sc.drainer().is_request_aborted(ar.req_id), "straggler aborted");
}

void test_cleanup_hooks_run_lifo() {
    ShutdownCoordinator sc({0, 100});
    std::vector<std::string> order;
    sc.register_hook("db", [&]() { order.push_back("db"); });
    sc.register_hook("cache", [&]() { order.push_back("cache"); });
    sc.register_hook("logger", [&]() { order.push_back("logger"); });
    sc.mark_ready();
    sc.begin_shutdown(0);
    check(order == std::vector<std::string>({"logger", "cache", "db"}), "hooks ran in LIFO order");
}

void test_cleanup_hook_failure_continues() {
    ShutdownCoordinator sc({0, 100});
    bool db_closed = false;
    sc.register_hook("db", [&]() { db_closed = true; });
    sc.register_hook("bad", []() { throw std::runtime_error("flush boom"); });
    sc.mark_ready();
    sc.begin_shutdown(0);
    check(db_closed, "subsequent LIFO hook still ran after exception");
    check(sc.metrics().hooks_failed == 1 && sc.metrics().hooks_executed == 1, "hook metrics ok");
}

void test_idempotent_repeated_sigterm() {
    ShutdownCoordinator sc({0, 1000});
    int hook_runs = 0;
    sc.register_hook("flush", [&]() { ++hook_runs; });
    sc.mark_ready();
    sc.begin_shutdown(0);
    sc.begin_shutdown(10);
    sc.begin_shutdown(20);
    check(hook_runs == 1, "repeated SIGTERM executed cleanup exactly once");
}

void test_prestop_zero_skips_directly_to_draining() {
    ShutdownCoordinator sc({0, 500});
    sc.mark_ready();
    const ConnId c = sc.open_connection();
    (void)sc.accept_request(c, 0);
    sc.begin_shutdown(0);
    check(sc.state() == LifecycleState::Draining, "skipped PreStopWait directly to Draining");
}

void test_metrics_track_drained_and_aborted() {
    ShutdownCoordinator sc({0, 500});
    sc.mark_ready();
    const ConnId c1 = sc.open_connection();
    const ConnId c2 = sc.open_connection();
    const AcceptResult r1 = sc.accept_request(c1, 0);
    (void)sc.accept_request(c2, 0);
    sc.begin_shutdown(10);
    check(sc.complete_request(r1.req_id, 100), "r1 drained");
    sc.advance_time(600);
    check(sc.metrics().completed_requests == 1 && sc.metrics().aborted_requests == 1,
          "1 drained + 1 aborted");
}

void test_end_to_end() {
    ShutdownCoordinator sc({200, 1000});
    std::vector<std::string> hooks;
    sc.register_hook("pool", [&]() { hooks.push_back("pool"); });
    sc.register_hook("metrics", [&]() { hooks.push_back("metrics"); });
    sc.mark_ready();

    const ConnId idle = sc.open_connection();
    const ConnId c1 = sc.open_connection();
    const AcceptResult r1 = sc.accept_request(c1, 0);
    sc.begin_shutdown(100);
    const AcceptResult r_prestop = sc.accept_request(c1, 150);
    check(r_prestop.status == AcceptStatus::Accepted, "accepted during PreStopWait");

    sc.advance_time(300);  // 进入 Draining，关闭空闲连接
    check(sc.drainer().is_connection_closed(idle), "idle closed");
    check(sc.accept_request(sc.open_connection(), 310).status == AcceptStatus::RejectedDraining,
          "new rejected");
    check(sc.complete_request(r1.req_id, 350), "r1 done");
    check(sc.complete_request(r_prestop.req_id, 400), "r_prestop done -> fast exit");
    check(sc.state() == LifecycleState::Stopped && !sc.liveness_ok(), "cleanly stopped");
    check(hooks == std::vector<std::string>({"metrics", "pool"}), "LIFO teardown complete");
}

}  // namespace archdesign::test
