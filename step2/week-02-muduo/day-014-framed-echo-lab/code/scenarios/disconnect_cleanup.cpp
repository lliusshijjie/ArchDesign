#include "review_scenarios.hpp"

#include "framed_echo_server.hpp"
#include "io_loop.hpp"
#include "scenario_support.hpp"

#include <iostream>
#include <string>
#include <sys/socket.h>
#include <thread>

namespace framed_echo::review {

bool scenario_disconnect_cleanup() {
    muduo_mini::IoLoop base;
    ServerConfig cfg{2, 32 * 1024, 1024 * 1024, 16 * 1024};
    bool ok = false;

    {
        FramedEchoServer server(&base, 0, cfg);
        server.start();

        std::thread driver([&]() {
            {
                UniqueFd client = connectLoopback(server.port(), 16 * 1024);
                server.waitConnCount(1, 2000);

                // Trigger outputBuffer_ backlog without hitting hard cap, then RST mid-drain.
                const std::string chunk = makeFrame(std::string(32 * 1024, 'D'));
                for (int i = 0; i < 6; ++i) {
                    sendAll(client.get(), chunk);
                }
                server.waitPendingBytes("echo#1", 64 * 1024, 2000);

                linger lg{1, 0};
                ::setsockopt(client.get(), SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
            }

            const bool evicted = server.waitConnDestroyed("echo#1", 2000);
            const std::size_t active_after_rst = server.activeConnectionCount();

            // Verify server remains healthy for a fresh connection.
            UniqueFd probe = connectLoopback(server.port(), 16 * 1024);
            sendAll(probe.get(), makeFrame("still-alive"));
            const std::string probe_reply = recvFrame(probe.get());
            probe.reset();
            server.waitConnDestroyed("echo#2", 2000);

            const auto snaps = server.snapshots();
            printSnapshots("disconnect_cleanup", snaps);
            std::cout << "disconnect_cleanup active_after_rst=" << active_after_rst
                      << " probe_reply=" << probe_reply << '\n';

            ok = evicted &&
                 active_after_rst == 0 &&
                 probe_reply == "still-alive" &&
                 snaps.size() == 2 &&
                 snaps[0].pending_bytes_at_close > 0 &&
                 !snaps[0].closed_by_cap &&
                 snaps[0].map_erased &&
                 snaps[0].channel_removed &&
                 snaps[0].destroyed &&
                 snaps[1].destroyed;
            base.quit();
        });

        base.loop();
        driver.join();
    }
    return ok;
}

} // namespace framed_echo::review
