// outlier_detector.hpp
//
// 被动异常点检测（Outlier Detection）：连续错误/错误率摘除、指数退避与最大摘除比例上限。

#pragma once

#include <map>
#include <string>

#include "common.hpp"

namespace archdesign {

class OutlierDetector {
public:
    explicit OutlierDetector(OutlierConfig config = {});

    void record(const std::string& endpoint_id, bool success, Ms now_ms,
                std::size_t total_endpoints);
    bool is_ejected(const std::string& endpoint_id, Ms now_ms) const;
    int ejection_count(const std::string& endpoint_id) const;
    Ms ejected_until(const std::string& endpoint_id) const;
    std::size_t active_ejected_count(Ms now_ms) const;

private:
    struct Stats {
        int consecutive_errors = 0;
        int window_calls = 0;
        int window_errors = 0;
        int ejection_count = 0;
        Ms ejected_until_ms = 0;
    };

    bool can_eject(std::size_t total_endpoints, Ms now_ms) const;
    void eject(Stats& s, Ms now_ms);

    OutlierConfig config_;
    std::map<std::string, Stats> stats_;
};

}  // namespace archdesign
