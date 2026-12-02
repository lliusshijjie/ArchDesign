#include "test_support.hpp"
#include "wal_record.hpp"

#include <chrono>
#include <cstdio>
#include <future>
#include <iostream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace mini_wal::test {

namespace {

using namespace std::chrono_literals;

// Hold the writer between fflush and file sync while the test queues more work.
struct SyncGate {
    std::promise<void> entered;
    std::promise<void> release;
    std::future<void> released = release.get_future();

    void pause() {
        entered.set_value();
        require(released.wait_for(5s) == std::future_status::ready, "sync gate timed out");
    }

    void wait_until_entered() {
        require(entered.get_future().wait_for(5s) == std::future_status::ready,
                "writer did not reach sync");
    }
};

}  // namespace

void batching() {
    const TempWal serial;
    {
        GroupCommit wal(serial.path());
        for (std::uint32_t value = 1; value <= 5; ++value) {
            require(wal.submit({1, value}).get() == value, "unexpected serial LSN");
        }
        require(wal.sync_count() == 5, "serial commits must use five syncs");
    }

    const TempWal grouped;
    SyncGate gate;
    bool first_sync = true;
    {
        GroupCommit wal(grouped.path(), [&](std::FILE* file) {
            if (std::exchange(first_sync, false)) {
                gate.pause();
            }
            mini_wal::detail::sync_file(file);
        });
        auto first = wal.submit({1, 1});
        gate.wait_until_entered();
        std::array<std::future<Lsn>, 4> next;
        for (std::size_t i = 0; i < next.size(); ++i) {
            next[i] = wal.submit({1, static_cast<std::uint32_t>(i + 2)});
        }
        const bool waiting_for_sync = first.wait_for(0s) == std::future_status::timeout;
        gate.release.set_value();

        require(waiting_for_sync, "request acknowledged before file sync");
        require(first.get() == 1, "unexpected first LSN");
        for (std::size_t i = 0; i < next.size(); ++i) {
            require(next[i].get() == i + 2, "batch acknowledgements must follow LSN order");
        }
        require(wal.sync_count() == 2, "expected a batch of one then a batch of four");
    }

    const auto restored = recover(grouped.path());
    require(!restored.short_tail && restored.last_lsn == 5 && restored.values.at(1) == 5 &&
                restored.values == recover(serial.path()).values,
            "grouped and serial replay must agree");
    std::cout << "[  OK  ] batching (5 serial syncs, 2 grouped syncs)\n";
}

void sync_failure() {
    const TempWal log;
    SyncGate gate;
    {
        GroupCommit wal(log.path(), [&](std::FILE*) {
            gate.pause();
            throw std::runtime_error("injected sync failure");
        });
        auto active = wal.submit({1, 10});
        gate.wait_until_entered();
        auto queued = wal.submit({2, 20});
        gate.release.set_value();

        require_error<std::runtime_error>([&] { active.get(); }, "injected sync failure");
        require_error<std::runtime_error>([&] { queued.get(); }, "injected sync failure");
        require(wal.sync_count() == 0, "failed sync counted as success");
        require_error<std::logic_error>([&] { wal.submit({3, 30}); }, "writer stopped");
    }
    const auto visible = recover(log.path());
    require(visible.last_lsn == 1 && visible.values.at(1) == 10 && !visible.values.contains(2),
            "the active frame reached the OS but the queued frame was never written");
    std::cout << "[  OK  ] sync-failure (active and queued requests both received errors)\n";
}

}  // namespace mini_wal::test
