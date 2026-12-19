#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

// 精简版异常实例摘除器：支持连续 5xx 摘除、max_ejection_percent 上限与定时恢复。
class OutlierMonitor {
public:
    OutlierMonitor(uint32_t consecutive_5xx_limit = 2,
                   int64_t base_ejection_ms = 100,
                   uint32_t max_ejection_percent = 50);

    bool recordResult(const std::string& endpoint_id,
                      int http_status,
                      int64_t now_ms,
                      const std::vector<std::string>& cluster_endpoint_ids);
    size_t recoverExpired(int64_t now_ms);

    std::set<std::string> ejectedSet() const;
    bool isEjected(const std::string& endpoint_id) const;

private:
    struct State {
        uint32_t consecutive_5xx = 0;
        bool ejected = false;
        uint32_t ejection_count = 0;
        int64_t eject_until_ms = 0;
    };

    uint32_t consecutive_5xx_limit_ = 2;
    int64_t base_ejection_ms_ = 100;
    uint32_t max_ejection_percent_ = 50;
    std::map<std::string, State> states_;
};
