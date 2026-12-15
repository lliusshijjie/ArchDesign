#include "review_scenarios.hpp"

#include "framed_echo_server.hpp"
#include "io_loop.hpp"
#include "scenario_support.hpp"

#include <chrono>
#include <string>
#include <thread>

namespace framed_echo::review {

bool scenario_framing() {
    muduo_mini::IoLoop base;
    ServerConfig cfg{2, 64 * 1024, 256 * 1024, 0};
    bool ok = false;

    {
        FramedEchoServer server(&base, 0, cfg);
        server.start();

        std::thread driver([&]() {
            UniqueFd c1 = connectLoopback(server.port(), 0);
            UniqueFd c2 = connectLoopback(server.port(), 0);
            server.waitConnCount(2, 2000);

            // Split header (2 + 2 bytes) and split payload ("hel" + "lo").
            const std::string f1 = makeFrame("hello");
            sendAll(c1.get(), f1.substr(0, 2));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            sendAll(c1.get(), f1.substr(2, 5));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            sendAll(c1.get(), f1.substr(7));
            const std::string r1 = recvFrame(c1.get());

            // Coalesced 2 frames + partial 3rd frame, then remaining bytes.
            const std::string fa = makeFrame("alpha");
            const std::string fb = makeFrame("beta");
            const std::string fg = makeFrame("gamma");
            sendAll(c1.get(), fa + fb + fg.substr(0, 6));
            const std::string ra = recvFrame(c1.get());
            const std::string rb = recvFrame(c1.get());
            sendAll(c1.get(), fg.substr(6));
            const std::string rg = recvFrame(c1.get());

            sendAll(c2.get(), makeFrame("peer-2-ok"));
            const std::string r2 = recvFrame(c2.get());

            c1.reset();
            c2.reset();
            server.waitConnDestroyed("echo#1", 2000);
            server.waitConnDestroyed("echo#2", 2000);

            const auto snaps = server.snapshots();
            printSnapshots("framing", snaps);
            ok = snaps.size() == 2 &&
                 r1 == "hello" && ra == "alpha" && rb == "beta" && rg == "gamma" &&
                 r2 == "peer-2-ok" &&
                 snaps[0].accept_tid == server.baseTid() &&
                 snaps[1].accept_tid == server.baseTid() &&
                 snaps[0].io_tid != snaps[1].io_tid &&
                 snaps[0].frames_echoed == 4 &&
                 snaps[1].frames_echoed == 1 &&
                 snaps[0].destroyed && snaps[1].destroyed;
            base.quit();
        });

        base.loop();
        driver.join();
    }
    return ok;
}

} // namespace framed_echo::review
