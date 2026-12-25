// demo.cpp
//
// Day 55 迷你基础设施工具箱演示。

#include <atomic>
#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    MiniInfraApp app("demo-svc", 4, 64, RejectPolicy::CallerRuns);
    app.start();
    app.on_shutdown([]() { std::cout << "[shutdown] hook: close_db\n"; });
    app.on_shutdown([]() { std::cout << "[shutdown] hook: flush_metrics\n"; });

    std::atomic<int> processed{0};
    for (int i = 0; i < 8; ++i) {
        app.submit_work("job", [&]() { processed.fetch_add(1); });
    }
    app.reload_config({{"log_level", "debug"}});
    app.obs().log(LogLevel::Debug, "trace enabled", {{"password", "hunter2"}});
    app.shutdown();

    std::cout << "[summary] processed=" << processed.load()
              << " logs=" << app.obs().logs().size() << "\n";
    std::cout << app.obs().scrape();
}

}  // namespace archdesign::test
