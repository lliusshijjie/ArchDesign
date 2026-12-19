#pragma once

#include <cstdint>
#include <string>

enum class OverloadAction {
    kDisableKeepalive,      // 轻度过载：关闭 Keep-Alive 促尽快释放空闲连接内存
    kStopAcceptingRequests  // 重度过载：在代理入口直接 503 拒接新请求
};

struct ActionTriggerConfig {
    OverloadAction action = OverloadAction::kDisableKeepalive;
    double activate_threshold = 0.75;   // >= 该值时激活
    double recover_threshold = 0.65;    // <= 该值时恢复（迟滞区间防抖动）
};

struct IngressDecision {
    bool allowed = true;
    int http_status = 200;
    bool keep_alive = true;
    std::string reason;
};

struct OverloadMetrics {
    uint64_t total_requests = 0;
    uint64_t allowed_requests = 0;
    uint64_t rejected_503_overload = 0;
    uint64_t keepalive_disabled_count = 0;
    uint64_t health_bypass_allowed = 0;
};
