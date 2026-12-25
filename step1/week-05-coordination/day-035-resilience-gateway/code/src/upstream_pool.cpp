#include "upstream_pool.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

UpstreamPool::UpstreamPool(int outlier_consecutive_errors, Ms outlier_ejection_ms,
                           int outlier_max_ejection_percent)
    : outlier_consecutive_errors_(std::max(1, outlier_consecutive_errors)),
      outlier_ejection_ms_(std::max<Ms>(1, outlier_ejection_ms)),
      outlier_max_ejection_percent_(std::max(0, outlier_max_ejection_percent)) {}

bool UpstreamPool::update_backends(std::uint64_t epoch, std::vector<BackendSpec> specs) {
    if (epoch <= config_epoch_) return false;
    config_epoch_ = epoch;
    backends_ = std::move(specs);
    return true;
}

std::uint64_t UpstreamPool::config_epoch() const { return config_epoch_; }

std::string UpstreamPool::pick(Ms now_ms, const std::string& exclude_id) {
    if (backends_.empty()) return "";
    std::vector<const BackendSpec*> usable;
    for (const auto& b : backends_) {
        if (b.healthy && !is_ejected(b.id, now_ms)) usable.push_back(&b);
    }
    if (usable.empty()) {
        // Panic mode：无可用健康节点时回退到全部已注册节点。
        for (const auto& b : backends_) usable.push_back(&b);
    }

    if (usable.size() > 1 && !exclude_id.empty()) {
        std::vector<const BackendSpec*> filtered;
        for (const auto* b : usable) {
            if (b->id != exclude_id) filtered.push_back(b);
        }
        if (!filtered.empty()) usable = std::move(filtered);
    }

    const std::size_t idx = rr_cursor_ % usable.size();
    ++rr_cursor_;
    return usable[idx]->id;
}

BackendCallResult UpstreamPool::invoke(const std::string& backend_id, const GatewayRequest& req,
                                       Ms timeout_ms, Ms now_ms) {
    BackendSpec* target = nullptr;
    for (auto& b : backends_) {
        if (b.id == backend_id) {
            target = &b;
            break;
        }
    }
    if (target == nullptr) {
        return BackendCallResult{StatusCode::UpstreamError, "", 0, false};
    }

    if (!req.idempotency_key.empty()) {
        auto it = idempotency_ledger_.find(req.idempotency_key);
        if (it != idempotency_ledger_.end()) {
            record_outcome(backend_id, true, now_ms);
            return BackendCallResult{StatusCode::Ok, it->second, target->latency_ms, true};
        }
    }

    if (target->always_fail) {
        record_outcome(backend_id, false, now_ms);
        return BackendCallResult{StatusCode::UpstreamError, "", target->latency_ms, false};
    }
    if (target->fail_next_n > 0) {
        --target->fail_next_n;
        record_outcome(backend_id, false, now_ms);
        return BackendCallResult{StatusCode::UpstreamError, "", target->latency_ms, false};
    }

    if (target->timeout_after_commit) {
        // 模拟扣款已落账但回包超时；后续带相同 idempotency_key 的重试只会返回已提交回执。
        target->timeout_after_commit = false;
        ++actual_executions_;
        const std::string receipt = "committed:" + req.route + ":" + req.key;
        if (!req.idempotency_key.empty()) {
            idempotency_ledger_[req.idempotency_key] = receipt;
        }
        record_outcome(backend_id, false, now_ms);
        return BackendCallResult{StatusCode::Timeout, "", timeout_ms, false};
    }

    if (target->latency_ms > timeout_ms) {
        record_outcome(backend_id, false, now_ms);
        return BackendCallResult{StatusCode::Timeout, "", timeout_ms, false};
    }

    ++actual_executions_;
    const std::string body = "ok:" + req.route + ":" + req.key;
    if (!req.idempotency_key.empty()) {
        idempotency_ledger_[req.idempotency_key] = body;
    }
    record_outcome(backend_id, true, now_ms);
    return BackendCallResult{StatusCode::Ok, body, target->latency_ms, false};
}

void UpstreamPool::set_backend_fault(const std::string& backend_id, bool always_fail,
                                     int fail_next_n, bool timeout_after_commit, Ms latency_ms) {
    for (auto& b : backends_) {
        if (b.id == backend_id) {
            b.always_fail = always_fail;
            b.fail_next_n = fail_next_n;
            b.timeout_after_commit = timeout_after_commit;
            b.latency_ms = latency_ms;
            break;
        }
    }
}

bool UpstreamPool::is_ejected(const std::string& backend_id, Ms now_ms) const {
    auto it = outlier_.find(backend_id);
    if (it == outlier_.end()) return false;
    return now_ms < it->second.ejected_until_ms;
}

std::uint64_t UpstreamPool::actual_executions() const { return actual_executions_; }

void UpstreamPool::record_outcome(const std::string& backend_id, bool success, Ms now_ms) {
    OutlierState& s = outlier_[backend_id];
    if (success) {
        s.consecutive_errors = 0;
        return;
    }
    ++s.consecutive_errors;
    if (now_ms < s.ejected_until_ms) return;
    if (s.consecutive_errors >= outlier_consecutive_errors_) {
        const std::size_t ejected = active_ejected_count(now_ms);
        if (outlier_max_ejection_percent_ > 0 &&
            (ejected + 1) * 100 <=
                backends_.size() * static_cast<std::size_t>(outlier_max_ejection_percent_)) {
            s.ejected_until_ms = now_ms + outlier_ejection_ms_;
            s.consecutive_errors = 0;
        }
    }
}

std::size_t UpstreamPool::active_ejected_count(Ms now_ms) const {
    std::size_t count = 0;
    for (const auto& [id, s] : outlier_) {
        if (now_ms < s.ejected_until_ms) ++count;
    }
    return count;
}

}  // namespace archdesign
