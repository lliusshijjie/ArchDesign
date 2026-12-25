// demo.cpp
//
// 演示完整优雅关闭时序：Running -> SIGTERM -> PreStopWait -> Draining -> Stopped + LIFO Hooks。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    ShutdownCoordinator sc({200, 1000});
    sc.register_hook("db_pool", []() { std::cout << "  [hook] closed db_pool\n"; });
    sc.register_hook("log_flush", []() { std::cout << "  [hook] flushed logs\n"; });
    sc.mark_ready();

    const ConnId idle = sc.open_connection();
    const ConnId c1 = sc.open_connection();
    const AcceptResult r1 = sc.accept_request(c1, 0);
    sc.begin_shutdown(100);
    std::cout << "after SIGTERM: readiness=" << sc.readiness_ok()
              << ", liveness=" << sc.liveness_ok() << "\n";
    sc.advance_time(300);
    std::cout << "after PreStopWait: idle_closed=" << sc.drainer().is_connection_closed(idle)
              << ", in_flight=" << sc.drainer().in_flight_count() << "\n";
    (void)sc.complete_request(r1.req_id, 350);
    std::cout << "after drain: state=Stopped, completed=" << sc.metrics().completed_requests
              << ", hooks_executed=" << sc.metrics().hooks_executed << "\n";
}

}  // namespace archdesign::test
