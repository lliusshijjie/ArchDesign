// shutdown_coordinator.hpp
//
// 优雅关闭协调器：探针分离（readiness/liveness）、PreStop 等待、Draining、
// 提前退出与 LIFO 资源清理钩子（容错继续）。

#pragma once

#include <functional>
#include <string>
#include <vector>

#include "common.hpp"
#include "connection_drainer.hpp"

namespace archdesign {

class ShutdownCoordinator {
public:
    explicit ShutdownCoordinator(ShutdownConfig config = {});

    void mark_ready();
    bool liveness_ok() const;
    bool readiness_ok() const;
    LifecycleState state() const;

    void register_hook(std::string name, std::function<void()> fn);
    ConnId open_connection(bool keep_alive = true);
    AcceptResult accept_request(ConnId conn_id, Ms now_ms);
    bool complete_request(ReqId req_id, Ms now_ms);

    // 幂等 SIGTERM 触发入口。
    void begin_shutdown(Ms now_ms);
    void advance_time(Ms now_ms);

    const ShutdownMetrics& metrics() const;
    const ConnectionDrainer& drainer() const;

private:
    void enter_draining(Ms now_ms);
    void finish_stopped();

    struct Hook {
        std::string name;
        std::function<void()> fn;
    };

    ShutdownConfig config_;
    LifecycleState state_ = LifecycleState::Starting;
    Ms pre_stop_until_ms_ = 0;
    Ms drain_deadline_ms_ = 0;
    bool hooks_ran_ = false;
    ConnectionDrainer drainer_;
    std::vector<Hook> hooks_;
    ShutdownMetrics metrics_;
};

}  // namespace archdesign
