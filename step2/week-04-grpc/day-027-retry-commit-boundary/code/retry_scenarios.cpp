#include "retry_scenarios.hpp"
#include "retry_engine.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

}  // namespace

int runPreVsPostHeaderCommitScenario()
{
    std::cout << "=== Scenario 1: pre_vs_post_header_commit ===\n";

    RetryPolicy policy;
    policy.max_attempts = 4;
    policy.initial_backoff_ms = 10;
    policy.max_backoff_ms = 80;
    policy.backoff_multiplier = 2.0;
    policy.per_rpc_retry_buffer_limit = 128;

    RetryChannel channel(policy);
    const std::vector<std::string> req{"order-create:42"};

    // A. 收到响应头之前连续 2 次 UNAVAILABLE -> 从重试缓存重放，第 3 次成功。
    const RetryResult pre_header = channel.execute(req, [](int attempt, const std::vector<std::string>& chunks) {
        require(chunks.size() == 1 && chunks[0] == "order-create:42", "request replayed intact");
        if (attempt < 3) {
            return AttemptOutcome{/*sent_initial_headers=*/false, RpcStatus::kUnavailable, std::nullopt, ""};
        }
        return AttemptOutcome{/*sent_initial_headers=*/true, RpcStatus::kOk, std::nullopt, "order-42-ok"};
    });
    require(pre_header.final_status == RpcStatus::kOk && pre_header.attempts_made == 3 &&
                pre_header.commit_reason == CommitReason::kInitialHeadersReceived &&
                pre_header.remaining_retry_buffer_bytes == 0 &&
                pre_header.backoff_delays_ms == std::vector<int>({10, 20}),
            "pre-header UNAVAILABLE retries with exponential backoff and frees buffer on commit");
    std::cout << "[pre-header UNAVAILABLE x2] attempts=" << pre_header.attempts_made
              << " status=" << rpcStatusName(pre_header.final_status)
              << " commit=" << commitReasonName(pre_header.commit_reason)
              << " backoffs=[10,20]ms\n";

    // B. 收到响应初始头之后才中途 UNAVAILABLE -> 已越过提交边界，绝不重试（attempts == 1）！
    const RetryResult post_header = channel.execute(req, [](int /*attempt*/, const std::vector<std::string>&) {
        return AttemptOutcome{/*sent_initial_headers=*/true, RpcStatus::kUnavailable, std::nullopt, ""};
    });
    require(post_header.final_status == RpcStatus::kUnavailable && post_header.attempts_made == 1 &&
                post_header.commit_reason == CommitReason::kInitialHeadersReceived &&
                post_header.remaining_retry_buffer_bytes == 0,
            "post-header UNAVAILABLE must NOT retry because call is already committed");
    std::cout << "[post-header UNAVAILABLE] attempts=" << post_header.attempts_made
              << " status=" << rpcStatusName(post_header.final_status)
              << " commit=" << commitReasonName(post_header.commit_reason) << "\n";

    // C. 响应头前的不可重试错误 INVALID_ARGUMENT -> 立即提交不重试。
    const RetryResult non_retry = channel.execute(req, [](int /*attempt*/, const std::vector<std::string>&) {
        return AttemptOutcome{false, RpcStatus::kInvalidArgument, std::nullopt, ""};
    });
    require(non_retry.final_status == RpcStatus::kInvalidArgument && non_retry.attempts_made == 1 &&
                non_retry.commit_reason == CommitReason::kNonRetryableStatus,
            "non-retryable status commits immediately");
    std::cout << "[pre-header INVALID_ARGUMENT] attempts=" << non_retry.attempts_made
              << " commit=" << commitReasonName(non_retry.commit_reason) << "\n";

    std::cout << "PASS: Scenario 1 verified pre-header retry vs post-header commit boundary.\n";
    return 0;
}

int runBufferOverflowAndPushbackScenario()
{
    std::cout << "=== Scenario 2: buffer_overflow_and_pushback ===\n";

    RetryPolicy policy;
    policy.max_attempts = 4;
    policy.initial_backoff_ms = 10;
    policy.per_rpc_retry_buffer_limit = 64;

    RetryChannel channel(policy);

    // A. 请求体总计 128B > per_rpc_retry_buffer_limit(64B) -> 发送阶段即提交并释放缓存，即使响应头前失败也不重放。
    const std::vector<std::string> big_req{std::string(40, 'A'), std::string(88, 'B')};
    const RetryResult overflow = channel.execute(big_req, [](int /*attempt*/, const std::vector<std::string>&) {
        return AttemptOutcome{false, RpcStatus::kUnavailable, std::nullopt, ""};
    });
    require(overflow.attempts_made == 1 && overflow.commit_reason == CommitReason::kRetryBufferOverflow &&
                overflow.peak_retry_buffer_bytes == 40 && overflow.remaining_retry_buffer_bytes == 0,
            "retry buffer overflow commits call before attempt failure");
    std::cout << "[buffer overflow 128B > 64B] attempts=" << overflow.attempts_made
              << " peak_buf=" << overflow.peak_retry_buffer_bytes
              << "B commit=" << commitReasonName(overflow.commit_reason) << "\n";

    // B. 服务端 grpc-retry-pushback-ms：第 1 次给 45ms 覆盖退避，第 2 次给 -1 强制停止重试。
    const std::vector<std::string> small_req{"ping"};
    const RetryResult pushback = channel.execute(small_req, [](int attempt, const std::vector<std::string>&) {
        if (attempt == 1) {
            return AttemptOutcome{false, RpcStatus::kUnavailable, 45, ""};
        }
        return AttemptOutcome{false, RpcStatus::kUnavailable, -1, ""};
    });
    require(pushback.attempts_made == 2 && pushback.commit_reason == CommitReason::kServerPushbackStop &&
                pushback.backoff_delays_ms == std::vector<int>({45}),
            "positive pushback overrides backoff and negative pushback stops retries");
    std::cout << "[server pushback 45ms then -1] attempts=" << pushback.attempts_made
              << " delay=" << pushback.backoff_delays_ms[0]
              << "ms commit=" << commitReasonName(pushback.commit_reason) << "\n";

    std::cout << "PASS: Scenario 2 verified retry buffer limit commit and server pushback control.\n";
    return 0;
}

int runThrottleBucketProtectionScenario()
{
    std::cout << "=== Scenario 3: throttle_bucket_protection ===\n";

    RetryPolicy policy;
    policy.max_attempts = 3;
    policy.initial_backoff_ms = 5;
    policy.per_rpc_retry_buffer_limit = 64;

    // max_tokens=10.0, token_ratio=0.5, 阈值=5.0：仅当 tokens > 5.0 时放行自动重试。
    RetryThrottle throttle(10.0, 0.5);
    RetryChannel channel(policy, &throttle);
    const std::vector<std::string> req{"q"};

    auto always_fail = [](int, const std::vector<std::string>&) {
        return AttemptOutcome{false, RpcStatus::kUnavailable, std::nullopt, ""};
    };

    // RPC #1：10 -> 9 -> 8 -> 7（3 次尝试，全部在阈值之上）
    const RetryResult r1 = channel.execute(req, always_fail);
    require(r1.attempts_made == 3 && r1.commit_reason == CommitReason::kMaxAttemptsReached,
            "RPC#1 retries full 3 attempts while bucket is healthy");

    // RPC #2：7 -> 6 (允许重试) -> 5 (达到阈值 <= 5.0，立刻节流停在 2 次尝试！)
    const RetryResult r2 = channel.execute(req, always_fail);
    require(r2.attempts_made == 2 && r2.commit_reason == CommitReason::kThrottled,
            "RPC#2 hits throttle threshold at tokens == 5.0");

    // RPC #3：tokens=5.0 -> 失败扣至 4.0 <= 5.0，直接 1 次收口不再重试！
    const RetryResult r3 = channel.execute(req, always_fail);
    require(r3.attempts_made == 1 && r3.commit_reason == CommitReason::kThrottled,
            "RPC#3 throttled to single attempt to avoid retry storm");
    std::cout << "[storm throttled] rpc1_attempts=" << r1.attempts_made
              << " rpc2_attempts=" << r2.attempts_made
              << " rpc3_attempts=" << r3.attempts_made
              << " tokens=" << throttle.tokens() << "\n";

    // 后端恢复：连续 5 次成功请求（+0.5 * 5 -> 4.0 -> 6.5），
    // 确保即便下一次 RPC 首试失败扣 1.0 后（6.5 -> 5.5）仍严格高于阈值 5.0，从而恢复重试资格。
    for (int i = 0; i < 5; ++i) {
        const RetryResult ok = channel.execute(req, [](int, const std::vector<std::string>&) {
            return AttemptOutcome{true, RpcStatus::kOk, std::nullopt, "ok"};
        });
        require(ok.final_status == RpcStatus::kOk, "recovery call succeeds");
    }
    require(throttle.allowRetry() && throttle.tokens() > throttle.threshold(),
            "tokens replenished above threshold");

    const RetryResult r4 = channel.execute(req, [](int attempt, const std::vector<std::string>&) {
        if (attempt == 1) {
            return AttemptOutcome{false, RpcStatus::kUnavailable, std::nullopt, ""};
        }
        return AttemptOutcome{true, RpcStatus::kOk, std::nullopt, "recovered"};
    });
    require(r4.final_status == RpcStatus::kOk && r4.attempts_made == 2,
            "retries resume once throttle bucket recovers");
    std::cout << "[recovered] tokens=" << throttle.tokens()
              << " rpc4_attempts=" << r4.attempts_made
              << " status=" << rpcStatusName(r4.final_status) << "\n";

    std::cout << "PASS: Scenario 3 verified gRFC A6 retry throttling and token recovery.\n";
    return 0;
}

int runAllScenarios()
{
    if (runPreVsPostHeaderCommitScenario() != 0) {
        return 1;
    }
    if (runBufferOverflowAndPushbackScenario() != 0) {
        return 1;
    }
    if (runThrottleBucketProtectionScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 027 SCENARIOS PASSED\n";
    return 0;
}
