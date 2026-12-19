#pragma once

#include <cstdint>
#include <string>

struct OutlierConfig {
    uint32_t consecutive_5xx_threshold = 3;
    int64_t base_ejection_time_ms = 100;
    int64_t max_ejection_time_ms = 500;
    uint32_t max_ejection_percent = 50;      // 最多允许摘除 50% 的实例
    uint32_t healthy_panic_threshold = 50;   // 健康比例低于 50% 时进入 panic 模式（路由忽略摘除标记）
};

struct HostHealth {
    std::string host_id;
    uint32_t consecutive_5xx = 0;
    bool ejected = false;
    uint32_t ejection_count = 0;
    int64_t ejected_at_ms = 0;
    int64_t eject_until_ms = 0;
    int64_t last_ejection_duration_ms = 0;
};
