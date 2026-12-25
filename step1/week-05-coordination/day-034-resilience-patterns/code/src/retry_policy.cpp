#include "retry_policy.hpp"

#include <algorithm>

namespace archdesign {

Ms RetryPolicy::compute_backoff_ms(int retry_index, std::mt19937_64& rng) const {
    const int exp = std::min(std::max(0, retry_index), 20);
    const Ms raw = std::min(max_delay_ms, base_delay_ms * (1LL << exp));
    if (raw <= 0 || jitter == JitterMode::None) return std::max<Ms>(0, raw);

    if (jitter == JitterMode::Full) {
        std::uniform_int_distribution<Ms> dist(0, raw);
        return dist(rng);
    }

    // Equal jitter: [raw/2, raw]
    const Ms half = raw / 2;
    std::uniform_int_distribution<Ms> dist(0, raw - half);
    return half + dist(rng);
}

RetryBudget::RetryBudget(double max_tokens, double tokens_per_request, double initial_tokens,
                         double retry_cost)
    : max_tokens_(std::max(0.0, max_tokens)),
      tokens_per_request_(std::max(0.0, tokens_per_request)),
      retry_cost_(std::max(0.0, retry_cost)),
      tokens_(std::min(std::max(0.0, max_tokens), std::max(0.0, initial_tokens))) {}

void RetryBudget::on_request() {
    tokens_ = std::min(max_tokens_, tokens_ + tokens_per_request_);
}

bool RetryBudget::try_consume() {
    if (tokens_ + 1e-9 < retry_cost_) return false;
    tokens_ = std::max(0.0, tokens_ - retry_cost_);
    return true;
}

double RetryBudget::tokens() const { return tokens_; }

}  // namespace archdesign
