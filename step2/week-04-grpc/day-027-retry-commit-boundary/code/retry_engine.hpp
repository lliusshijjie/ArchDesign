#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

enum class RpcStatus : int {
    kOk = 0,
    kInvalidArgument = 3,
    kDeadlineExceeded = 4,
    kResourceExhausted = 8,
    kUnavailable = 14
};

const char* rpcStatusName(RpcStatus status);

enum class CommitReason {
    kNone,
    kInitialHeadersReceived,
    kNonRetryableStatus,
    kRetryBufferOverflow,
    kServerPushbackStop,
    kMaxAttemptsReached,
    kThrottled
};

const char* commitReasonName(CommitReason reason);

// 对齐 gRFC A6 / retry_service_config.cc 的方法级重试策略。
struct RetryPolicy {
    int max_attempts = 4;
    int initial_backoff_ms = 10;
    int max_backoff_ms = 100;
    double backoff_multiplier = 2.0;
    size_t per_rpc_retry_buffer_limit = 64;
    std::set<RpcStatus> retryable_codes{RpcStatus::kUnavailable};
};

// 对齐 src/core/client_channel/retry_throttle.cc：
// 失败减 1.0，成功加 token_ratio；仅当 tokens > max_tokens / 2 时允许自动重试，防止雪崩。
class RetryThrottle {
public:
    RetryThrottle(double max_tokens, double token_ratio);

    void recordFailure();
    void recordSuccess();
    bool allowRetry() const;

    double tokens() const { return tokens_; }
    double threshold() const { return max_tokens_ / 2.0; }

private:
    double max_tokens_ = 10.0;
    double token_ratio_ = 0.5;
    double tokens_ = 10.0;
};

struct AttemptOutcome {
    bool sent_initial_headers = false;
    RpcStatus status = RpcStatus::kOk;
    std::optional<int> pushback_ms;  // 对应服务端返回头 grpc-retry-pushback-ms；<0 表示禁止重试
    std::string response_body;
};

struct RetryResult {
    RpcStatus final_status = RpcStatus::kOk;
    CommitReason commit_reason = CommitReason::kNone;
    int attempts_made = 0;
    size_t peak_retry_buffer_bytes = 0;
    size_t remaining_retry_buffer_bytes = 0;
    bool committed = false;
    std::vector<int> backoff_delays_ms;
    std::string response_body;
};

// 对齐 src/core/client_channel/retry_filter.cc：
// 负责缓存请求分片、监控提交边界（收到响应头 / 缓冲超限 / 不可重试码 / 服务端 pushback / 节流）并执行受控重放。
class RetryChannel {
public:
    using BackendFn = std::function<AttemptOutcome(int attempt_number, const std::vector<std::string>& replayed_chunks)>;

    RetryChannel(RetryPolicy policy, RetryThrottle* throttle = nullptr);

    RetryResult execute(const std::vector<std::string>& request_chunks, const BackendFn& backend) const;

private:
    bool isRetryable(RpcStatus code) const;

    RetryPolicy policy_;
    RetryThrottle* throttle_ = nullptr;
};
