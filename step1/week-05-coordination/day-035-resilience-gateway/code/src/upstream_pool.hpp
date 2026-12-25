// upstream_pool.hpp
//
// 路由上游池：单调 config_epoch fencing、轮询、被动 Outlier 摘除与后端幂等账本。

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

struct BackendCallResult {
    StatusCode status = StatusCode::Ok;
    std::string body;
    Ms latency_ms = 0;
    bool from_idempotency_cache = false;
};

class UpstreamPool {
public:
    UpstreamPool(int outlier_consecutive_errors = 2, Ms outlier_ejection_ms = 1000,
                 int outlier_max_ejection_percent = 50);

    // 仅接受严格递增的 epoch，拒绝过期控制面快照。
    bool update_backends(std::uint64_t epoch, std::vector<BackendSpec> specs);
    std::uint64_t config_epoch() const;

    std::string pick(Ms now_ms, const std::string& exclude_id = "");
    BackendCallResult invoke(const std::string& backend_id, const GatewayRequest& req,
                             Ms timeout_ms, Ms now_ms);

    void set_backend_fault(const std::string& backend_id, bool always_fail,
                           int fail_next_n = 0, bool timeout_after_commit = false,
                           Ms latency_ms = 5);
    bool is_ejected(const std::string& backend_id, Ms now_ms) const;
    std::uint64_t actual_executions() const;

private:
    struct OutlierState {
        int consecutive_errors = 0;
        Ms ejected_until_ms = 0;
    };

    void record_outcome(const std::string& backend_id, bool success, Ms now_ms);
    std::size_t active_ejected_count(Ms now_ms) const;

    int outlier_consecutive_errors_;
    Ms outlier_ejection_ms_;
    int outlier_max_ejection_percent_;

    std::uint64_t config_epoch_ = 0;
    std::vector<BackendSpec> backends_;
    std::size_t rr_cursor_ = 0;
    std::map<std::string, OutlierState> outlier_;
    std::map<std::string, std::string> idempotency_ledger_;
    std::uint64_t actual_executions_ = 0;
};

}  // namespace archdesign
