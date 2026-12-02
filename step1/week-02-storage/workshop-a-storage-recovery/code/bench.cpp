#include "tests/test_support.hpp"
#include "engine.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace arch::test {

namespace {

void print_bench_header() {
    std::cout << std::left << std::setw(16) << "CONFIG" << std::right << std::setw(9)
              << "USER_B" << std::setw(10) << "WAL_B" << std::setw(11) << "SST_B" << std::setw(10)
              << "MFT_B" << std::setw(12) << "WRITE_B" << std::setw(8) << "AMP" << std::setw(7)
              << "SSTS" << std::setw(8) << "COMP" << std::setw(10) << "WALL_MS" << '\n';
}

}  // namespace

bool bench_write_amplification() {
    std::cout << "\n-- G. 写放大：compaction 触发阈值的影响（1500 条写入，不 fsync） --\n";
    print_bench_header();
    bool ok = true;
    for (const std::size_t trigger : {std::size_t{2}, std::size_t{4}, std::size_t{8},
                                      std::size_t{1000000}}) {
        Engine::Options options;
        options.memtable_limit = 512;
        options.compaction_trigger = trigger;
        options.fsync_wal = false;
        options.fsync_sst = false;
        options.fsync_manifest = false;

        TempDir directory;
        const Workload workload{1500, 32, 0};
        const auto start = std::chrono::steady_clock::now();
        auto engine = std::make_unique<Engine>(directory.path(), options, nullptr);
        for (std::size_t index = 0; index < workload.ops; ++index) {
            engine->put(workload.key(index), workload.value(index));
        }
        engine->close();
        const auto elapsed = ms_since(start);
        const auto stats = engine->stats();

        const auto amplification = stats.user_bytes == 0
                                       ? 0.0
                                       : static_cast<double>(stats.total_write_bytes()) /
                                             static_cast<double>(stats.user_bytes);
        std::cout << std::left << std::setw(16)
                  << ("trigger=" + (trigger > 1000 ? std::string("off")
                                                  : std::to_string(trigger)))
                  << std::right << std::setw(9) << stats.user_bytes << std::setw(10)
                  << stats.wal_bytes << std::setw(11) << stats.sst_bytes << std::setw(10)
                  << stats.manifest_bytes << std::setw(12) << stats.total_write_bytes()
                  << std::setw(8) << std::fixed << std::setprecision(2) << amplification
                  << std::setprecision(6) << std::setw(7) << stats.ssts << std::setw(8)
                  << stats.compactions << std::setw(10) << format_ms(elapsed) << '\n';

        if (stats.total_write_bytes() < stats.user_bytes) {
            ok = false;
        }
        if (trigger <= 8 && stats.compactions == 0) {
            ok = false;
        }
    }
    return ok;
}

bool bench_latency() {
    std::cout << "\n-- H. fsync 对写入延迟的影响（1000 条写入，memtable 不 flush） --\n";
    std::cout << std::left << std::setw(18) << "MODE" << std::right << std::setw(7) << "OPS"
              << std::setw(10) << "P50_US" << std::setw(10) << "P99_US" << std::setw(10)
              << "MAX_US" << std::setw(12) << "WALL_MS" << std::setw(9) << "FSYNCS" << '\n';

    bool ok = true;
    for (const bool fsync : {false, true}) {
        Engine::Options options;
        options.memtable_limit = 1u << 20;
        options.compaction_trigger = 1000000;
        options.fsync_wal = fsync;
        options.fsync_sst = fsync;
        options.fsync_manifest = fsync;

        TempDir directory;
        const Workload workload{1000, 64, 0};
        std::vector<double> latencies;
        latencies.reserve(workload.ops);

        const auto start = std::chrono::steady_clock::now();
        auto engine = std::make_unique<Engine>(directory.path(), options, nullptr);
        for (std::size_t index = 0; index < workload.ops; ++index) {
            const auto op_start = std::chrono::steady_clock::now();
            engine->put(workload.key(index), workload.value(index));
            latencies.push_back(
                std::chrono::duration<double, std::micro>(
                    std::chrono::steady_clock::now() - op_start)
                    .count());
        }
        engine->close();
        const auto elapsed = ms_since(start);
        const auto stats = engine->stats();

        std::sort(latencies.begin(), latencies.end());
        const auto percentile = [&latencies](double ratio) {
            const auto index = static_cast<std::size_t>(
                static_cast<double>(latencies.size() - 1) * ratio);
            return latencies[index];
        };

        std::cout << std::left << std::setw(18)
                  << (fsync ? "fsync=on" : "fsync=off") << std::right << std::setw(7)
                  << workload.ops << std::setw(10) << std::fixed << std::setprecision(1)
                  << percentile(0.50) << percentile(0.99) << latencies.back()
                  << std::setprecision(2) << std::setw(12) << format_ms(elapsed)
                  << std::setw(9) << stats.fsyncs << '\n';

        // close() 里截断 WAL 一定会 fsync 一次，所以 off 也不是严格的 0。
        if (fsync && stats.fsyncs < workload.ops) {
            ok = false;
        }
        if (!fsync && stats.fsyncs > 2) {
            ok = false;
        }
    }
    return ok;
}

bool bench_recovery() {
    std::cout << "\n-- I. 恢复时间随数据量增长（memtable=4KB，compaction=8） --\n";
    std::cout << std::left << std::setw(10) << "OPS" << std::right << std::setw(12)
              << "ONDISK_B" << std::setw(7) << "SSTS" << std::setw(10) << "REPLAY"
              << std::setw(12) << "REOPEN_MS" << std::setw(12) << "WRITE_MS" << '\n';

    bool ok = true;
    for (const std::size_t ops : {std::size_t{500}, std::size_t{2000}, std::size_t{5000}}) {
        Engine::Options options;
        options.memtable_limit = 4096;
        options.compaction_trigger = 8;
        options.fsync_wal = false;
        options.fsync_sst = false;
        options.fsync_manifest = false;

        TempDir directory;
        const Workload workload{ops, 32, 0};
        auto engine = std::make_unique<Engine>(directory.path(), options, nullptr);
        const auto write_start = std::chrono::steady_clock::now();
        for (std::size_t index = 0; index < workload.ops; ++index) {
            engine->put(workload.key(index), workload.value(index));
        }
        engine->close();
        const auto write_ms = ms_since(write_start);
        engine.reset();

        std::uint64_t on_disk = 0;
        for (const auto& entry : fs::directory_iterator(directory.path())) {
            if (entry.is_regular_file()) {
                on_disk += file_size_of(entry.path());
            }
        }

        const auto open_start = std::chrono::steady_clock::now();
        Engine recovered(directory.path(), options, nullptr);
        const auto open_ms = ms_since(open_start);
        const auto stats = recovered.stats();

        std::cout << std::left << std::setw(10) << ops << std::right << std::setw(12)
                  << on_disk << std::setw(7) << stats.ssts << std::setw(10)
                  << stats.wal_records_replayed << std::setw(12) << std::fixed
                  << std::setprecision(2) << open_ms << std::setw(12) << write_ms << '\n';

        if (stats.ssts == 0 && ops > 100) {
            ok = false;
        }
    }
    return ok;
}

}  // namespace arch::test
