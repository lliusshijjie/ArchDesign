#include "deadline_scenarios.hpp"
#include "deadline_context.hpp"

#include <atomic>
#include <chrono>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

long long elapsedMs(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - start)
        .count();
}

}  // namespace

int runTimeoutEncodingAndShortCircuitScenario()
{
    std::cout << "=== Scenario 1: timeout_encoding_and_short_circuit ===\n";

    // 1. 验证 grpc-timeout 编码与解码覆盖 n / u / m / S / M / H 与过期 0n。
    struct Case {
        std::chrono::nanoseconds input;
        std::string expected_wire;
    };
    const std::vector<Case> cases{
        {std::chrono::nanoseconds(-50), "0n"},
        {std::chrono::nanoseconds(500), "500n"},
        {std::chrono::milliseconds(150), "150000u"},
        {std::chrono::seconds(120), "120000m"},
        {std::chrono::hours(30), "108000S"}
    };

    for (const auto& c : cases) {
        const std::string wire = encodeGrpcTimeout(c.input);
        std::chrono::nanoseconds decoded{0};
        require(wire == c.expected_wire,
                "wire mismatch: got " + wire + " expected " + c.expected_wire);
        require(decodeGrpcTimeout(wire, decoded), "decode must succeed for " + wire);
        if (c.input.count() > 0) {
            require(decoded == c.input, "roundtrip matches for " + wire);
        } else {
            require(decoded.count() == 0, "negative budget clamps to 0n");
        }
        std::cout << "  [grpc-timeout] input=" << c.input.count() << "ns -> wire=" << wire << "\n";
    }

    std::chrono::nanoseconds dummy{0};
    require(!decodeGrpcTimeout("12x", dummy) && !decodeGrpcTimeout("m", dummy),
            "invalid grpc-timeout rejected");

    // 2. 已过期的 deadline 在发包前直接本地短路返回 DEADLINE_EXCEEDED，wire_sent == 0。
    auto expired_ctx = CallContext::createRoot("client-A", std::chrono::milliseconds(-5));
    int wire_requests_sent = 0;
    CallOutcome outcome = expired_ctx->checkStatus();
    if (outcome == CallOutcome::kOk) {
        ++wire_requests_sent;
    }
    require(outcome == CallOutcome::kDeadlineExceeded && wire_requests_sent == 0,
            "expired deadline short-circuits before network I/O");
    std::cout << "[short-circuit] status=" << callOutcomeName(outcome)
              << " wire_requests_sent=" << wire_requests_sent << "\n";

    std::cout << "PASS: Scenario 1 verified grpc-timeout encoding and expired short-circuit.\n";
    return 0;
}

int runMultihopDeadlinePropagationScenario()
{
    std::cout << "=== Scenario 2: multihop_deadline_propagation ===\n";

    const auto t0 = std::chrono::steady_clock::now();
    std::mutex log_mu;
    std::vector<std::string> cleanup_log;
    auto recordCleanup = [&](std::string entry) {
        std::lock_guard<std::mutex> lk(log_mu);
        cleanup_log.push_back(std::move(entry));
    };

    // 3 跳调用链：Client A (120ms 总预算) -> Gateway B (本地耗时 30ms) -> Slow Backend C (计划耗时 600ms)。
    auto ctx_a = CallContext::createRoot("client-A", std::chrono::milliseconds(120));
    std::string wire_ab;
    auto ctx_b = ctx_a->deriveChild("gateway-B", std::chrono::milliseconds(500), wire_ab);
    ctx_b->registerCleanup([&]() { recordCleanup("B:release-slot"); });

    // B 先消耗 30ms 本地逻辑，再向 C 传播剩余预算（而非重置为新的 120ms！）。
    require(ctx_b->waitWorkOrInterrupt(std::chrono::milliseconds(30)) == CallOutcome::kOk,
            "B local work finishes inside budget");

    std::string wire_bc;
    auto ctx_c = ctx_b->deriveChild("backend-C", std::chrono::milliseconds(500), wire_bc);
    std::chrono::nanoseconds bc_budget{0};
    require(decodeGrpcTimeout(wire_bc, bc_budget), "decode wire_bc");
    const auto bc_ms = std::chrono::duration_cast<std::chrono::milliseconds>(bc_budget).count();
    require(bc_ms > 0 && bc_ms <= 95,
            "B propagated shrunk remaining budget to C (not fresh 120ms)");

    ctx_c->registerCleanup([&]() { recordCleanup("C:release-db-conn"); });
    ctx_c->registerCleanup([&]() { recordCleanup("C:abort-query"); });

    // 后端 C 试图阻塞 600ms，但将在 ~120ms 时被 deadline 唤醒并清理资源。
    const CallOutcome c_out = ctx_c->waitWorkOrInterrupt(std::chrono::milliseconds(600));
    const long long total_ms = elapsedMs(t0);

    // 网关 B 观察到下游超时并同步收敛。
    const CallOutcome b_out = ctx_b->checkStatus();
    ctx_b->runCleanupsOnce();

    require(c_out == CallOutcome::kDeadlineExceeded, "C aborts with DEADLINE_EXCEEDED");
    require(b_out == CallOutcome::kDeadlineExceeded, "B observes DEADLINE_EXCEEDED");
    require(total_ms >= 100 && total_ms < 350, "aborted near 120ms deadline, long before 600ms");

    require(cleanup_log.size() == 3 &&
                cleanup_log[0] == "C:abort-query" &&
                cleanup_log[1] == "C:release-db-conn" &&
                cleanup_log[2] == "B:release-slot",
            "LIFO cleanup hooks ran promptly on deadline expiry");

    std::cout << "[budget] wire_A->B=" << wire_ab << " wire_B->C=" << wire_bc
              << " (" << bc_ms << "ms) elapsed=" << total_ms << "ms"
              << " C_status=" << callOutcomeName(c_out)
              << " cleanups=" << cleanup_log.size() << "\n";
    std::cout << "PASS: Scenario 2 verified shrunk deadline propagation and prompt LIFO cleanup.\n";
    return 0;
}

int runExplicitCancelAndCleanupScenario()
{
    std::cout << "=== Scenario 3: explicit_cancel_and_cleanup ===\n";

    const auto t0 = std::chrono::steady_clock::now();
    std::mutex log_mu;
    std::vector<std::string> cleanup_log;
    auto recordCleanup = [&](std::string entry) {
        std::lock_guard<std::mutex> lk(log_mu);
        cleanup_log.push_back(std::move(entry));
    };

    // 宽松 2000ms deadline，验证 40ms 时主动 cancel() 产生的是 CANCELLED 而非 DEADLINE_EXCEEDED。
    auto ctx_a = CallContext::createRoot("client-A", std::chrono::milliseconds(2000));
    std::string wire_ab;
    auto ctx_b = ctx_a->deriveChild("gateway-B", std::chrono::milliseconds(2000), wire_ab);
    ctx_b->registerCleanup([&]() { recordCleanup("B:cancel-cleanup"); });

    std::string wire_bc;
    auto ctx_c = ctx_b->deriveChild("backend-C", std::chrono::milliseconds(2000), wire_bc);
    ctx_c->registerCleanup([&]() { recordCleanup("C:release-lock"); });
    ctx_c->registerCleanup([&]() { recordCleanup("C:close-cursor"); });

    CallOutcome c_outcome = CallOutcome::kOk;
    std::thread backend_worker([&]() {
        c_outcome = ctx_c->waitWorkOrInterrupt(std::chrono::milliseconds(1500));
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    ctx_a->cancel("user navigated away");
    backend_worker.join();
    const long long total_ms = elapsedMs(t0);

    require(c_outcome == CallOutcome::kCancelled, "C receives CANCELLED (not DEADLINE_EXCEEDED)");
    require(ctx_b->isCancelled() && ctx_c->isCancelled(), "cancel propagated A -> B -> C");
    require(total_ms >= 30 && total_ms < 400, "C interrupted promptly around 40ms");
    require(cleanup_log.size() == 3, "both C (2 hooks) and B (1 hook) cleaned up once");

    // 重复调用 runCleanupsOnce 必须幂等。
    ctx_c->runCleanupsOnce();
    ctx_b->runCleanupsOnce();
    require(cleanup_log.size() == 3, "cleanup hooks are idempotent");

    std::cout << "[explicit cancel] elapsed=" << total_ms << "ms"
              << " C_status=" << callOutcomeName(c_outcome)
              << " cleanups=" << cleanup_log.size() << "\n";
    std::cout << "PASS: Scenario 3 verified A->B->C cancellation propagation and idempotent LIFO cleanup.\n";
    return 0;
}

int runAllScenarios()
{
    if (runTimeoutEncodingAndShortCircuitScenario() != 0) {
        return 1;
    }
    if (runMultihopDeadlinePropagationScenario() != 0) {
        return 1;
    }
    if (runExplicitCancelAndCleanupScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 025 SCENARIOS PASSED\n";
    return 0;
}
