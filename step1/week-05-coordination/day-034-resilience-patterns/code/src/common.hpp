// common.hpp
//
// 韧性模式的最小类型：ErrorKind、CallResult、DeadlineContext、JitterMode、CircuitState。

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

namespace archdesign {

using Ms = std::int64_t;

enum class ErrorKind {
    Ok,
    Timeout,
    DeadlineExceeded,
    Unavailable,
    RateLimited,
    BadRequest,
    CircuitOpen,
    BulkheadFull,
    RetryBudgetExhausted
};

inline bool is_retryable(ErrorKind err) {
    return err == ErrorKind::Timeout || err == ErrorKind::Unavailable ||
           err == ErrorKind::RateLimited;
}

struct CallResult {
    ErrorKind error = ErrorKind::Ok;
    std::string payload;
    Ms latency_ms = 0;
    int attempts = 0;
    int retries_used = 0;
};

struct DeadlineContext {
    Ms deadline_ms = 0;

    Ms remaining_ms(Ms now_ms) const { return deadline_ms - now_ms; }
    bool expired(Ms now_ms) const { return now_ms >= deadline_ms; }
    DeadlineContext child(Ms now_ms, Ms local_timeout_ms) const {
        const Ms local_dl = now_ms + std::max<Ms>(0, local_timeout_ms);
        return DeadlineContext{std::min(deadline_ms, local_dl)};
    }
};

enum class JitterMode {
    None,
    Full,
    Equal
};

enum class CircuitState {
    Closed,
    Open,
    HalfOpen
};

}  // namespace archdesign
