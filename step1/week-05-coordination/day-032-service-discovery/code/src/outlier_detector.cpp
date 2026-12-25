#include "outlier_detector.hpp"

#include <algorithm>

namespace archdesign {

OutlierDetector::OutlierDetector(OutlierConfig config) : config_(config) {}

void OutlierDetector::record(const std::string& endpoint_id, bool success, Ms now_ms,
                             std::size_t total_endpoints) {
    Stats& s = stats_[endpoint_id];
    ++s.window_calls;
    if (success) {
        s.consecutive_errors = 0;
        return;
    }

    ++s.consecutive_errors;
    ++s.window_errors;

    if (now_ms < s.ejected_until_ms) return;

    const bool consecutive_trip =
        config_.consecutive_errors > 0 && s.consecutive_errors >= config_.consecutive_errors;
    const bool rate_trip =
        config_.min_requests > 0 && s.window_calls >= config_.min_requests &&
        (static_cast<double>(s.window_errors) / static_cast<double>(s.window_calls)) >=
            config_.error_rate_threshold;

    if ((consecutive_trip || rate_trip) && can_eject(total_endpoints, now_ms)) {
        eject(s, now_ms);
    }
}

bool OutlierDetector::is_ejected(const std::string& endpoint_id, Ms now_ms) const {
    auto it = stats_.find(endpoint_id);
    if (it == stats_.end()) return false;
    return now_ms < it->second.ejected_until_ms;
}

int OutlierDetector::ejection_count(const std::string& endpoint_id) const {
    auto it = stats_.find(endpoint_id);
    return it == stats_.end() ? 0 : it->second.ejection_count;
}

Ms OutlierDetector::ejected_until(const std::string& endpoint_id) const {
    auto it = stats_.find(endpoint_id);
    return it == stats_.end() ? 0 : it->second.ejected_until_ms;
}

std::size_t OutlierDetector::active_ejected_count(Ms now_ms) const {
    std::size_t count = 0;
    for (const auto& [id, s] : stats_) {
        if (now_ms < s.ejected_until_ms) ++count;
    }
    return count;
}

bool OutlierDetector::can_eject(std::size_t total_endpoints, Ms now_ms) const {
    if (total_endpoints == 0 || config_.max_ejection_percent <= 0) return false;
    const std::size_t ejected = active_ejected_count(now_ms);
    // 严格遵守 max_ejection_percent，防止级联故障摘除全部节点。
    return (ejected + 1) * 100 <=
           total_endpoints * static_cast<std::size_t>(config_.max_ejection_percent);
}

void OutlierDetector::eject(Stats& s, Ms now_ms) {
    ++s.ejection_count;
    const int shift = std::min(s.ejection_count - 1, 10);
    const Ms duration = std::min(config_.max_ejection_ms, config_.base_ejection_ms * (1LL << shift));
    s.ejected_until_ms = now_ms + duration;
    s.consecutive_errors = 0;
    s.window_calls = 0;
    s.window_errors = 0;
}

}  // namespace archdesign
