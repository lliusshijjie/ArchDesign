#pragma once

#include "outlier_types.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// 模拟 Envoy 被动异常实例摘除（对应 source/common/upstream/outlier_detection_impl.cc）。
class OutlierDetector {
public:
    explicit OutlierDetector(OutlierConfig config = OutlierConfig{});

    void addHost(const std::string& host_id);
    // 记录一次上游返回码；返回本次调用是否触发了新的摘除。
    bool recordHttpResponse(const std::string& host_id, int http_status, int64_t now_ms);
    // 扫描到期实例并自动恢复接流；返回本次恢复的实例数。
    size_t checkUneject(int64_t now_ms);

    bool isPanicMode() const;
    std::vector<std::string> routableHosts() const;
    size_t ejectedCount() const;
    uint64_t ejectionBlockedByCapCount() const { return ejection_blocked_by_cap_; }
    const HostHealth& hostState(const std::string& host_id) const;

private:
    OutlierConfig cfg_;
    std::map<std::string, HostHealth> hosts_;
    uint64_t ejection_blocked_by_cap_ = 0;
};
