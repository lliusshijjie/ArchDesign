#include "review_scenarios.hpp"

#include "framed_echo_server.hpp"
#include "io_loop.hpp"
#include "scenario_support.hpp"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>

namespace framed_echo::review {

bool scenario_slow_isolation() {
    muduo_mini::IoLoop base;
    ServerConfig cfg{2, 64 * 1024, 256 * 1024, 16 * 1024};
    bool ok = false;

    {
        FramedEchoServer server(&base, 0, cfg);
        server.start();

        std::thread driver([&]() {
            UniqueFd slow = connectLoopback(server.port(), 16 * 1024);
            UniqueFd healthy = connectLoopback(server.port(), 16 * 1024);
            server.waitConnCount(2, 2000);

            // Slow client blasts 12 x 32 KiB frames without ever calling recv().
            const std::string big_frame = makeFrame(std::string(32 * 1024, 'S'));
            for (int i = 0; i < 12; ++i) {
                sendAll(slow.get(), big_frame);
            }
            const bool slow_evicted = server.waitConnDestroyed("echo#1", 3000);

            // Healthy client on IO2 continues normal framed echoes with low latency.
            bool healthy_ok = true;
            std::int64_t max_ms = 0;
            for (int i = 0; i < 5; ++i) {
                const std::string msg = "health-" + std::to_string(i);
                const auto t0 = std::chrono::steady_clock::now();
                sendAll(healthy.get(), makeFrame(msg));
                const std::string got = recvFrame(healthy.get());
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
                if (ms > max_ms) {
                    max_ms = ms;
                }
                if (got != msg) {
                    healthy_ok = false;
                }
            }

            slow.reset();
            healthy.reset();
            server.waitConnDestroyed("echo#2", 2000);

            const auto snaps = server.snapshots();
            printSnapshots("slow_isolation", snaps);
            std::cout << "slow_isolation healthy_ok=" << healthy_ok
                      << " healthy_max_ms=" << max_ms << '\n';

            ok = slow_evicted &&
                 snaps.size() == 2 &&
                 snaps[0].io_tid != snaps[1].io_tid &&
                 snaps[0].high_water_hits >= 1 &&
                 snaps[0].closed_by_cap &&
                 snaps[0].peak_output_bytes <= cfg.max_output_bytes + big_frame.size() &&
                 snaps[0].map_erased && snaps[0].channel_removed && snaps[0].destroyed &&
                 healthy_ok &&
                 max_ms < 200 &&
                 snaps[1].frames_echoed == 5 &&
                 !snaps[1].closed_by_cap;
            base.quit();
        });

        base.loop();
        driver.join();
    }
    return ok;
}

} // namespace framed_echo::review
