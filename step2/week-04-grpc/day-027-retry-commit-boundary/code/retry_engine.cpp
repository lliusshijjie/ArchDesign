#include "retry_engine.hpp"

#include <algorithm>
#include <cmath>

const char* rpcStatusName(RpcStatus status)
{
    switch (status) {
    case RpcStatus::kOk:
        return "OK";
    case RpcStatus::kInvalidArgument:
        return "INVALID_ARGUMENT";
    case RpcStatus::kDeadlineExceeded:
        return "DEADLINE_EXCEEDED";
    case RpcStatus::kResourceExhausted:
        return "RESOURCE_EXHAUSTED";
    case RpcStatus::kUnavailable:
        return "UNAVAILABLE";
    }
    return "UNKNOWN";
}

const char* commitReasonName(CommitReason reason)
{
    switch (reason) {
    case CommitReason::kNone:
        return "NONE";
    case CommitReason::kInitialHeadersReceived:
        return "INITIAL_HEADERS_RECEIVED";
    case CommitReason::kNonRetryableStatus:
        return "NON_RETRYABLE_STATUS";
    case CommitReason::kRetryBufferOverflow:
        return "RETRY_BUFFER_OVERFLOW";
    case CommitReason::kServerPushbackStop:
        return "SERVER_PUSHBACK_STOP";
    case CommitReason::kMaxAttemptsReached:
        return "MAX_ATTEMPTS_REACHED";
    case CommitReason::kThrottled:
        return "THROTTLED";
    }
    return "UNKNOWN";
}

RetryThrottle::RetryThrottle(double max_tokens, double token_ratio)
    : max_tokens_(max_tokens), token_ratio_(token_ratio), tokens_(max_tokens) {}

void RetryThrottle::recordFailure()
{
    tokens_ = std::max(0.0, tokens_ - 1.0);
}

void RetryThrottle::recordSuccess()
{
    tokens_ = std::min(max_tokens_, tokens_ + token_ratio_);
}

bool RetryThrottle::allowRetry() const
{
    return tokens_ > (max_tokens_ / 2.0);
}

RetryChannel::RetryChannel(RetryPolicy policy, RetryThrottle* throttle)
    : policy_(std::move(policy)), throttle_(throttle) {}

bool RetryChannel::isRetryable(RpcStatus code) const
{
    return policy_.retryable_codes.find(code) != policy_.retryable_codes.end();
}

RetryResult RetryChannel::execute(const std::vector<std::string>& request_chunks,
                                  const BackendFn& backend) const
{
    RetryResult result;
    std::vector<std::string> retry_buffer;
    size_t buffered_bytes = 0;

    auto commitAndFreeBuffer = [&](CommitReason reason) {
        if (!result.committed) {
            result.committed = true;
            result.commit_reason = reason;
            retry_buffer.clear();
            buffered_bytes = 0;
        }
    };

    // 发送请求分片进入重试缓存；若总大小超过 per_rpc_retry_buffer_limit，立刻提交当前调用并释放缓存。
    for (const auto& chunk : request_chunks) {
        if (!result.committed) {
            if (buffered_bytes + chunk.size() > policy_.per_rpc_retry_buffer_limit) {
                commitAndFreeBuffer(CommitReason::kRetryBufferOverflow);
            } else {
                retry_buffer.push_back(chunk);
                buffered_bytes += chunk.size();
                result.peak_retry_buffer_bytes = std::max(result.peak_retry_buffer_bytes, buffered_bytes);
            }
        }
    }

    int current_backoff_ms = policy_.initial_backoff_ms;

    for (int attempt = 1; attempt <= std::max(1, policy_.max_attempts); ++attempt) {
        result.attempts_made = attempt;
        const std::vector<std::string>& to_send = result.committed ? request_chunks : retry_buffer;
        const AttemptOutcome outcome = backend(attempt, to_send);

        // 1. 收到响应初始头（Initial-Metadata）是 gRPC 最核心的提交界线：
        //    一旦对端发回响应头，立即提交并释放重试缓存，即便后续正文中途报 UNAVAILABLE 也不得重放！
        if (outcome.sent_initial_headers) {
            commitAndFreeBuffer(CommitReason::kInitialHeadersReceived);
        }

        if (outcome.status == RpcStatus::kOk) {
            if (throttle_ != nullptr) {
                throttle_->recordSuccess();
            }
            commitAndFreeBuffer(CommitReason::kInitialHeadersReceived);
            result.final_status = RpcStatus::kOk;
            result.response_body = outcome.response_body;
            result.remaining_retry_buffer_bytes = buffered_bytes;
            return result;
        }

        if (throttle_ != nullptr) {
            throttle_->recordFailure();
        }

        // 已提交（响应头已到或重试缓存溢出）-> 直接收敛错误，绝不重试。
        if (result.committed) {
            result.final_status = outcome.status;
            result.remaining_retry_buffer_bytes = buffered_bytes;
            return result;
        }

        // 2. 不可重试状态码 -> 立即提交。
        if (!isRetryable(outcome.status)) {
            commitAndFreeBuffer(CommitReason::kNonRetryableStatus);
            result.final_status = outcome.status;
            result.remaining_retry_buffer_bytes = buffered_bytes;
            return result;
        }

        // 3. 服务端显式返回负 pushback（grpc-retry-pushback-ms < 0）-> 禁止重试。
        if (outcome.pushback_ms.has_value() && *outcome.pushback_ms < 0) {
            commitAndFreeBuffer(CommitReason::kServerPushbackStop);
            result.final_status = outcome.status;
            result.remaining_retry_buffer_bytes = buffered_bytes;
            return result;
        }

        // 4. 达到最大尝试次数 -> 提交。
        if (attempt >= policy_.max_attempts) {
            commitAndFreeBuffer(CommitReason::kMaxAttemptsReached);
            result.final_status = outcome.status;
            result.remaining_retry_buffer_bytes = buffered_bytes;
            return result;
        }

        // 5. 令牌桶节流触发（tokens <= max_tokens / 2）-> 停止重试保护后端。
        if (throttle_ != nullptr && !throttle_->allowRetry()) {
            commitAndFreeBuffer(CommitReason::kThrottled);
            result.final_status = outcome.status;
            result.remaining_retry_buffer_bytes = buffered_bytes;
            return result;
        }

        // 6. 计算下一次退避时间：若服务端提供非负 pushback，覆盖客户端退避并重置指数起点（gRFC A6）。
        int delay_ms = current_backoff_ms;
        if (outcome.pushback_ms.has_value()) {
            delay_ms = *outcome.pushback_ms;
            current_backoff_ms = policy_.initial_backoff_ms;
        } else {
            const double next_scaled = std::round(current_backoff_ms * policy_.backoff_multiplier);
            current_backoff_ms = std::min(policy_.max_backoff_ms, static_cast<int>(next_scaled));
        }
        result.backoff_delays_ms.push_back(delay_ms);
    }

    result.remaining_retry_buffer_bytes = buffered_bytes;
    return result;
}
