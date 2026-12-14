#include "phase_scenarios.hpp"
#include "async_scheduler.hpp"
#include "phase_engine.hpp"

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

namespace {

int countTraceMatches(const HttpRequest& req, const std::string& handler_name)
{
    int count = 0;
    for (const auto& ev : req.trace) {
        if (ev.handler_name == handler_name) {
            ++count;
        }
    }
    return count;
}

bool hasTraceActionPrefix(const HttpRequest& req, const std::string& handler_name, const std::string& prefix)
{
    for (const auto& ev : req.trace) {
        if (ev.handler_name == handler_name && ev.action.rfind(prefix, 0) == 0) {
            return true;
        }
    }
    return false;
}

PhaseEngine buildCorePipeline(AsyncScheduler& sched,
                              std::vector<std::string>& completion_order,
                              bool enable_async_limit_for_slow_uri)
{
    PhaseEngine engine;

    engine.registerHandler(PhaseId::kPostRead, "realip", [](HttpRequest&) {
        return HandlerResult::declined();
    });

    engine.registerHandler(PhaseId::kRewrite, "rewrite_normalize", [](HttpRequest& req) {
        if (req.uri == "/old-path") {
            req.uri = "/new-path";
        }
        return HandlerResult::declined();
    });

    engine.registerHandler(PhaseId::kPreAccess, "limit_req",
                           [&sched, &engine, enable_async_limit_for_slow_uri](HttpRequest& req) {
        if (!enable_async_limit_for_slow_uri || req.uri != "/limited") {
            return HandlerResult::declined();
        }
        if (req.limit_state == AsyncWaitState::kInit) {
            req.limit_state = AsyncWaitState::kWaiting;
            req.write_event_handler = [&engine, &req]() {
                engine.runPhases(req);
            };
            sched.scheduleAfterMs(80, [&req]() {
                req.limit_state = AsyncWaitState::kReady;
                req.write_event_handler();
            });
            return HandlerResult::again();
        }
        if (req.limit_state == AsyncWaitState::kReady) {
            return HandlerResult::declined();
        }
        return HandlerResult::again();
    });

    engine.registerHandler(PhaseId::kAccess, "ip_allow", [](HttpRequest& req) {
        return req.ip_allowed ? HandlerResult::ok() : HandlerResult::status(403);
    });

    engine.registerHandler(PhaseId::kAccess, "token_auth", [](HttpRequest& req) {
        return req.token_valid ? HandlerResult::ok() : HandlerResult::status(401);
    });

    engine.registerHandler(PhaseId::kContent, "static_content", [](HttpRequest& req) {
        req.response_body = "served:" + req.uri;
        return HandlerResult::ok();
    });

    engine.registerHandler(PhaseId::kLog, "access_log", [&completion_order](HttpRequest& req) {
        completion_order.push_back(req.id);
        return HandlerResult::ok();
    });

    engine.compile();
    return engine;
}

} // namespace

int runYieldAndResumeScenario()
{
    std::cout << "=== Scenario 1: yield_and_resume ===\n";
    AsyncScheduler sched;
    if (!sched.isValid()) {
        std::cerr << "FAIL: epoll scheduler init failed\n";
        return 1;
    }

    std::vector<std::string> completion_order;
    PhaseEngine engine = buildCorePipeline(sched, completion_order, true);

    HttpRequest req_a;
    req_a.id = "req-A";
    req_a.uri = "/limited";

    HttpRequest req_b;
    req_b.id = "req-B";
    req_b.uri = "/fast";

    engine.runPhases(req_a);
    const std::size_t parked_idx = req_a.phase_handler;
    std::cout << "[worker] req-A yielded at phase=" << phaseName(engine.entries().at(parked_idx).phase)
              << " handler_idx=" << parked_idx << " finalized=" << req_a.finalized << "\n";

    if (req_a.finalized || req_a.limit_state != AsyncWaitState::kWaiting) {
        std::cerr << "FAIL: req-A did not yield in PREACCESS\n";
        return 1;
    }

    // While req-A is parked in timerfd wait, req-B runs to completion on the same thread.
    engine.runPhases(req_b);
    std::cout << "[worker] req-B finished immediately: status=" << req_b.status_code
              << " body=" << req_b.response_body << "\n";
    if (!req_b.finalized || req_b.status_code != 200 || completion_order.size() != 1) {
        std::cerr << "FAIL: req-B blocked or failed while req-A was yielded\n";
        return 1;
    }

    const int fired = sched.runUntilIdle();
    std::cout << "[worker] timerfd fired=" << fired << " req-A resumed: status=" << req_a.status_code
              << " body=" << req_a.response_body << " realip_calls="
              << countTraceMatches(req_a, "realip") << "\n";

    if (fired != 1 || !req_a.finalized || req_a.status_code != 200) {
        std::cerr << "FAIL: req-A failed to resume to 200 OK\n";
        return 1;
    }
    if (countTraceMatches(req_a, "realip") != 1 || countTraceMatches(req_a, "rewrite_normalize") != 1) {
        std::cerr << "FAIL: earlier phases were unexpectedly re-executed on resume\n";
        return 1;
    }
    if (completion_order != std::vector<std::string>{"req-B", "req-A"}) {
        std::cerr << "FAIL: unexpected completion order\n";
        return 1;
    }

    std::cout << "PASS: Scenario 1 verified non-blocking yield at PREACCESS and resume without replaying earlier phases.\n";
    return 0;
}

int runSatisfyAnyVsAllScenario()
{
    std::cout << "=== Scenario 2: satisfy_any_vs_all ===\n";
    AsyncScheduler sched;
    std::vector<std::string> completion_order;
    PhaseEngine engine = buildCorePipeline(sched, completion_order, false);

    // Case A: satisfy_all where ip_allow denies (403) -> short-circuits before token_auth & content.
    HttpRequest r_all;
    r_all.id = "r-all-deny";
    r_all.uri = "/secret";
    r_all.satisfy = SatisfyMode::kAll;
    r_all.ip_allowed = false;
    r_all.token_valid = true;
    engine.runPhases(r_all);

    std::cout << "[satisfy all] status=" << r_all.status_code
              << " token_auth_calls=" << countTraceMatches(r_all, "token_auth")
              << " content_calls=" << countTraceMatches(r_all, "static_content")
              << " log_calls=" << r_all.log_calls << "\n";
    if (r_all.status_code != 403 || countTraceMatches(r_all, "token_auth") != 0 ||
        countTraceMatches(r_all, "static_content") != 0 || r_all.log_calls != 1) {
        std::cerr << "FAIL: satisfy_all did not short-circuit on 403\n";
        return 1;
    }

    // Case B: satisfy_any where ip_allow=403, token_auth=OK -> continues, wins, jumps past POST_ACCESS to CONTENT.
    HttpRequest r_any_ok;
    r_any_ok.id = "r-any-ok";
    r_any_ok.uri = "/secret";
    r_any_ok.satisfy = SatisfyMode::kAny;
    r_any_ok.ip_allowed = false;
    r_any_ok.token_valid = true;
    engine.runPhases(r_any_ok);

    std::cout << "[satisfy any pass] status=" << r_any_ok.status_code
              << " post_access_calls=" << countTraceMatches(r_any_ok, "core_post_access")
              << " content_calls=" << countTraceMatches(r_any_ok, "static_content") << "\n";
    if (r_any_ok.status_code != 200 || countTraceMatches(r_any_ok, "core_post_access") != 0 ||
        countTraceMatches(r_any_ok, "static_content") != 1) {
        std::cerr << "FAIL: satisfy_any did not bypass post_access on token success\n";
        return 1;
    }

    // Case C: satisfy_any where ip_allow=403 and token_auth=401 -> POST_ACCESS finalizes first access_code=403.
    HttpRequest r_any_deny;
    r_any_deny.id = "r-any-deny";
    r_any_deny.uri = "/secret";
    r_any_deny.satisfy = SatisfyMode::kAny;
    r_any_deny.ip_allowed = false;
    r_any_deny.token_valid = false;
    engine.runPhases(r_any_deny);

    std::cout << "[satisfy any deny] status=" << r_any_deny.status_code
              << " access_code=" << r_any_deny.access_code
              << " post_access_calls=" << countTraceMatches(r_any_deny, "core_post_access")
              << " log_calls=" << r_any_deny.log_calls << "\n";
    if (r_any_deny.status_code != 403 || countTraceMatches(r_any_deny, "core_post_access") != 1 ||
        countTraceMatches(r_any_deny, "static_content") != 0 || r_any_deny.log_calls != 1) {
        std::cerr << "FAIL: satisfy_any failing all handlers did not finalize at POST_ACCESS\n";
        return 1;
    }

    std::cout << "PASS: Scenario 2 verified satisfy_all short-circuit vs satisfy_any + POST_ACCESS convergence.\n";
    return 0;
}

int runRewriteJumpAndErrorFinalizeScenario()
{
    std::cout << "=== Scenario 3: rewrite_jump_and_error_finalize ===\n";
    AsyncScheduler sched;
    PhaseEngine engine;

    engine.registerHandler(PhaseId::kRewrite, "rewrite_redirect", [](HttpRequest& req) {
        req.uri = "/jumped";
        // Returning OK in a generic phase jumps directly to next phase's offset (`ph.next`).
        return HandlerResult::ok();
    });

    engine.registerHandler(PhaseId::kRewrite, "rewrite_secondary_skipped", [](HttpRequest&) {
        return HandlerResult::declined();
    });

    engine.registerHandler(PhaseId::kAccess, "async_auth_subreq", [&sched, &engine](HttpRequest& req) {
        if (req.auth_state == AsyncWaitState::kInit) {
            req.auth_state = AsyncWaitState::kWaiting;
            req.write_event_handler = [&engine, &req]() {
                engine.runPhases(req);
            };
            sched.scheduleAfterMs(50, [&req]() {
                req.auth_state = AsyncWaitState::kDenied;
                req.write_event_handler();
            });
            return HandlerResult::again();
        }
        if (req.auth_state == AsyncWaitState::kDenied) {
            return HandlerResult::status(403);
        }
        return HandlerResult::ok();
    });

    engine.registerHandler(PhaseId::kContent, "content_never_reached", [](HttpRequest&) {
        return HandlerResult::ok();
    });

    engine.registerHandler(PhaseId::kLog, "log_once", [](HttpRequest&) {
        return HandlerResult::ok();
    });

    engine.compile();

    HttpRequest req;
    req.id = "req-jump";
    req.uri = "/origin";
    engine.runPhases(req);

    if (req.finalized || countTraceMatches(req, "rewrite_secondary_skipped") != 0 ||
        !hasTraceActionPrefix(req, "rewrite_redirect", "OK -> jump next=")) {
        std::cerr << "FAIL: rewrite OK did not jump past secondary rewrite handler\n";
        return 1;
    }

    const int fired = sched.runUntilIdle();
    // Attempt a duplicate finalize to prove idempotence.
    engine.finalizeRequest(req, 500);

    std::cout << "[jump + async deny] fired=" << fired
              << " secondary_rewrite_calls=" << countTraceMatches(req, "rewrite_secondary_skipped")
              << " status=" << req.status_code
              << " content_calls=" << countTraceMatches(req, "content_never_reached")
              << " log_calls=" << req.log_calls << "\n";

    if (fired != 1 || req.status_code != 403 || !req.finalized ||
        countTraceMatches(req, "content_never_reached") != 0 || req.log_calls != 1) {
        std::cerr << "FAIL: async ACCESS deny or single LOG finalize violated\n";
        return 1;
    }

    std::cout << "PASS: Scenario 3 verified generic phase ph.next jump, async ACCESS deny, and single LOG finalize.\n";
    return 0;
}

int runAllScenarios()
{
    if (runYieldAndResumeScenario() != 0) {
        return 1;
    }
    if (runSatisfyAnyVsAllScenario() != 0) {
        return 1;
    }
    if (runRewriteJumpAndErrorFinalizeScenario() != 0) {
        return 1;
    }
    return 0;
}
