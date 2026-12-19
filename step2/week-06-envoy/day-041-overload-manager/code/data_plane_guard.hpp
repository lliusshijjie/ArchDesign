#pragma once

#include "overload_manager.hpp"

#include <string_view>

// 数据面入口过载守卫：把 OverloadManager 的动作状态落实到请求准入与响应头控制，并累计观测指标。
class DataPlaneGuard {
public:
    explicit DataPlaneGuard(const OverloadManager& manager);

    IngressDecision admitRequest(std::string_view path, bool client_wants_keepalive);
    const OverloadMetrics& metrics() const { return metrics_; }

private:
    const OverloadManager& manager_;
    OverloadMetrics metrics_;
};
