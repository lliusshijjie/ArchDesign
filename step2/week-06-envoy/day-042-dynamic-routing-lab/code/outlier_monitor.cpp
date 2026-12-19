#include "outlier_monitor.hpp"

OutlierMonitor::OutlierMonitor(uint32_t consecutive_5xx_limit,
                               int64_t base_ejection_ms,
                               uint32_t max_ejection_percent)
    : consecutive_5xx_limit_(consecutive_5xx_limit)
    , base_ejection_ms_(base_ejection_ms)
    , max_ejection_percent_(max_ejection_percent) {}

bool OutlierMonitor::recordResult(const std::string& endpoint_id,
                                  int http_status,
                                  int64_t now_ms,
                                  const std::vector<std::string>& cluster_endpoint_ids)
{
    State& st = states_[endpoint_id];
    if (st.ejected) {
        return false;
    }
    if (http_status < 500) {
        st.consecutive_5xx = 0;
        return false;
    }
    ++st.consecutive_5xx;
    if (st.consecutive_5xx < consecutive_5xx_limit_) {
        return false;
    }

    size_t ejected_in_cluster = 0;
    for (const auto& id : cluster_endpoint_ids) {
        if (isEjected(id)) {
            ++ejected_in_cluster;
        }
    }
    const size_t total = cluster_endpoint_ids.size();
    const double current_pct = (total == 0) ? 100.0
                                            : (100.0 * static_cast<double>(ejected_in_cluster) /
                                               static_cast<double>(total));
    if (current_pct >= static_cast<double>(max_ejection_percent_)) {
        return false;
    }

    st.ejected = true;
    ++st.ejection_count;
    st.consecutive_5xx = 0;
    st.eject_until_ms = now_ms + base_ejection_ms_ * static_cast<int64_t>(st.ejection_count);
    return true;
}

size_t OutlierMonitor::recoverExpired(int64_t now_ms)
{
    size_t recovered = 0;
    for (auto& [id, st] : states_) {
        (void)id;
        if (st.ejected && now_ms >= st.eject_until_ms) {
            st.ejected = false;
            st.consecutive_5xx = 0;
            ++recovered;
        }
    }
    return recovered;
}

std::set<std::string> OutlierMonitor::ejectedSet() const
{
    std::set<std::string> out;
    for (const auto& [id, st] : states_) {
        if (st.ejected) {
            out.insert(id);
        }
    }
    return out;
}

bool OutlierMonitor::isEjected(const std::string& endpoint_id) const
{
    auto it = states_.find(endpoint_id);
    return (it != states_.end()) && it->second.ejected;
}
