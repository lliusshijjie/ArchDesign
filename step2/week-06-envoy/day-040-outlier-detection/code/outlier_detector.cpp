#include "outlier_detector.hpp"

#include <algorithm>

OutlierDetector::OutlierDetector(OutlierConfig config) : cfg_(config) {}

void OutlierDetector::addHost(const std::string& host_id)
{
    hosts_.insert_or_assign(host_id, HostHealth{host_id});
}

size_t OutlierDetector::ejectedCount() const
{
    size_t cnt = 0;
    for (const auto& [id, h] : hosts_) {
        (void)id;
        if (h.ejected) {
            ++cnt;
        }
    }
    return cnt;
}

bool OutlierDetector::recordHttpResponse(const std::string& host_id,
                                         int http_status,
                                         int64_t now_ms)
{
    auto it = hosts_.find(host_id);
    if (it == hosts_.end()) {
        return false;
    }
    HostHealth& h = it->second;
    if (h.ejected) {
        return false;
    }

    // 只有 5xx 计入连续上游故障；2xx/3xx/4xx（含客户端错误）清零连续 5xx 计数。
    if (http_status < 500) {
        h.consecutive_5xx = 0;
        return false;
    }

    ++h.consecutive_5xx;
    if (h.consecutive_5xx < cfg_.consecutive_5xx_threshold) {
        return false;
    }

    // 检查 max_ejection_percent：按 Envoy 逻辑，当当前被摘除比例已达到/超过上限时拒绝继续摘除。
    const size_t total = hosts_.size();
    const size_t current_ejected = ejectedCount();
    const double current_pct = (total == 0) ? 0.0 : (100.0 * static_cast<double>(current_ejected) /
                                                     static_cast<double>(total));
    if (current_pct >= static_cast<double>(cfg_.max_ejection_percent)) {
        ++ejection_blocked_by_cap_;
        return false;
    }

    h.ejected = true;
    ++h.ejection_count;
    h.consecutive_5xx = 0;
    h.ejected_at_ms = now_ms;
    const int64_t duration = std::min<int64_t>(
        cfg_.base_ejection_time_ms * static_cast<int64_t>(h.ejection_count),
        cfg_.max_ejection_time_ms);
    h.last_ejection_duration_ms = duration;
    h.eject_until_ms = now_ms + duration;
    return true;
}

size_t OutlierDetector::checkUneject(int64_t now_ms)
{
    size_t recovered = 0;
    for (auto& [id, h] : hosts_) {
        (void)id;
        if (h.ejected && now_ms >= h.eject_until_ms) {
            h.ejected = false;
            h.consecutive_5xx = 0;
            ++recovered;
        }
    }
    return recovered;
}

bool OutlierDetector::isPanicMode() const
{
    if (hosts_.empty()) {
        return false;
    }
    const size_t healthy = hosts_.size() - ejectedCount();
    const double healthy_pct = 100.0 * static_cast<double>(healthy) / static_cast<double>(hosts_.size());
    return healthy_pct < static_cast<double>(cfg_.healthy_panic_threshold);
}

std::vector<std::string> OutlierDetector::routableHosts() const
{
    const bool panic = isPanicMode();
    std::vector<std::string> out;
    for (const auto& [id, h] : hosts_) {
        if (panic || !h.ejected) {
            out.push_back(id);
        }
    }
    return out;
}

const HostHealth& OutlierDetector::hostState(const std::string& host_id) const
{
    return hosts_.at(host_id);
}
