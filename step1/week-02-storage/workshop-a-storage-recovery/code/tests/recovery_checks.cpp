#include "recovery_scenarios.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace arch::test {

namespace {

void append_bytes(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::app);
    if (!out) {
        throw std::runtime_error("cannot append to " + path.string());
    }
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    if (!out) {
        throw std::runtime_error("append failed: " + path.string());
    }
}

void flip_byte(const fs::path& path, std::uint64_t offset) {
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!file) {
        throw std::runtime_error("cannot open " + path.string());
    }
    file.seekg(static_cast<std::streamoff>(offset));
    char byte = 0;
    file.read(&byte, 1);
    if (!file) {
        throw std::runtime_error("flip offset out of range");
    }
    file.clear();
    file.seekp(static_cast<std::streamoff>(offset));
    byte = static_cast<char>(byte ^ 0x5A);
    file.write(&byte, 1);
    file.flush();
    if (!file) {
        throw std::runtime_error("flip write failed");
    }
}

fs::path first_sst(const fs::path& directory) {
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(directory)) {
        const auto name = entry.path().filename().string();
        if (name.starts_with("sst-") && name.ends_with(".dat")) {
            files.push_back(entry.path());
        }
    }
    if (files.empty()) {
        throw std::runtime_error("no sst file to damage");
    }
    std::sort(files.begin(), files.end());
    return files.front();
}

// 记录“哪些操作已经向调用方确认过”，以及“这个 key 到底被写过哪些值”。
//
// pending 只存放崩溃那一刻正在执行、还没返回给调用方的那一次操作：
// 它可能已经落盘（属于合法的“未确认但已生效”），也可能没落盘。
// 不把它单独记下来，就会把这种情况误判成“确认过的数据丢了”。
struct Tracker {
    std::map<std::string, std::optional<std::string>> acked;
    std::map<std::string, std::optional<std::string>> pending;
    std::map<std::string, std::set<std::optional<std::string>>> written;
};

void apply_damage(Damage damage, const fs::path& directory, Result& result) {
    const auto wal = directory / std::string(Engine::wal_file);
    switch (damage) {
    case Damage::None:
        return;
    case Damage::TornHeader: {
        // magic(4) + type(1) + key_len(4) + value_len(4) = 13 字节，恰好半条记录头。
        std::string torn;
        torn += "WAL1";
        torn.push_back(static_cast<char>(0));
        put_u32(torn, 3);
        put_u32(torn, 0);
        append_bytes(wal, torn);
        result.note = "尾部追加 13 字节半条记录头";
        return;
    }
    case Damage::GarbageTail:
        append_bytes(wal, "xxxxx");
        result.note = "尾部追加 5 字节垃圾";
        return;
    case Damage::MidFileFlip: {
        const auto size = file_size_of(wal);
        flip_byte(wal, size / 2);
        result.note = "WAL 中间翻转 1 字节（模拟扇区静默损坏）";
        return;
    }
    case Damage::SstFlip: {
        const auto sst = first_sst(directory);
        const auto size = file_size_of(sst);
        if (size < 25) {
            throw std::runtime_error("sst too small to damage");
        }
        flip_byte(sst, 20);
        result.note = "SST 第 20 字节翻转（模拟落盘后损坏）";
        return;
    }
    }
}

}  // namespace

Result execute(const Spec& spec) {
    Result result;
    result.id = spec.id;
    result.name = spec.name;
    result.point = spec.crash_point.empty() ? "-" : spec.crash_point;
    result.occurrence = spec.occurrence;
    result.note = spec.note;

    TempDir directory;
    Tracker tracker;
    CrashInjection crash;
    if (!spec.crash_point.empty()) {
        crash = CrashInjection(CrashInjection::Plan{spec.crash_point, spec.occurrence});
    }

    {
        std::unique_ptr<Engine> engine;
        try {
            engine = std::make_unique<Engine>(directory.path(), spec.options,
                                              spec.crash_point.empty() ? nullptr : &crash);
        } catch (const std::exception& error) {
            result.passed = false;
            result.note = std::string("initial open failed: ") + error.what();
            return result;
        }

        for (std::size_t index = 0; index < spec.workload.ops; ++index) {
            const auto key = spec.workload.target(index);
            const bool is_delete = spec.workload.is_delete(index);
            std::optional<std::string> op_value;
            if (!is_delete) {
                op_value = spec.workload.value(index);
            }
            tracker.written[key].insert(op_value);
            tracker.pending[key] = op_value;

            try {
                if (is_delete) {
                    engine->erase(key);
                } else {
                    engine->put(key, *op_value);
                }
                tracker.acked[key] = op_value;
                tracker.pending.erase(key);
            } catch (const CrashSignal&) {
                result.crashed = true;
                break;
            }
        }

        if (result.crashed || spec.power_loss_at_end) {
            engine->power_loss();
        } else if (spec.close_cleanly) {
            engine->close();
        }

        const auto stats = engine->stats();
        result.fsyncs = stats.fsyncs;
        result.flushes = stats.flushes;
        result.compactions = stats.compactions;
    }

    apply_damage(spec.damage, directory.path(), result);

    const auto start = std::chrono::steady_clock::now();
    std::unique_ptr<Engine> recovered;
    try {
        recovered = std::make_unique<Engine>(directory.path(), spec.options, nullptr);
    } catch (const Corruption& error) {
        result.recovery_ms = ms_since(start);
        result.corruption_detected = true;
        result.acked = tracker.acked.size();
        result.passed = spec.expect_corruption;
        if (!spec.expect_corruption) {
            result.note = std::string("unexpected corruption: ") + error.what();
        } else {
            result.note = std::string("fail-stop：拒绝启动（") + error.what() + "）";
        }
        return result;
    } catch (const std::exception& error) {
        result.recovery_ms = ms_since(start);
        result.passed = false;
        result.note = std::string("reopen threw: ") + error.what();
        return result;
    }
    result.recovery_ms = ms_since(start);

    if (spec.expect_corruption) {
        result.passed = false;
        result.note = "期望检测到损坏，但恢复成功了（静默返回不可信数据更危险）";
        return result;
    }

    const auto stats = recovered->stats();
    result.truncated = stats.wal_truncated_bytes;
    result.replayed = stats.wal_records_replayed;
    result.ssts = stats.ssts;
    result.acked = tracker.acked.size();

    const auto snapshot = recovered->dump();

    // 1) 幽灵键 / 写不出来的值：任何情况下都不允许。
    for (const auto& [key, value] : snapshot) {
        const auto written = tracker.written.find(key);
        if (written == tracker.written.end()) {
            ++result.phantom;
            continue;
        }
        if (written->second.find(value) == written->second.end()) {
            ++result.bad_values;
        }
        if (value.has_value()) {
            ++result.present;
        }
    }

    // 2) 确认过的写入：严格模式下必须一条不少。
    //    唯一的例外是“崩溃时正在执行的那次操作已经生效”：那是允许的
    //    （未确认的操作可以提交，但不能凭空消失）。
    for (const auto& [key, value] : tracker.acked) {
        const auto it = snapshot.find(key);
        const std::optional<std::string> actual =
            it == snapshot.end() ? std::nullopt : it->second;
        if (actual == value) {
            continue;
        }
        const auto pending = tracker.pending.find(key);
        if (pending != tracker.pending.end() && pending->second == actual) {
            ++result.unacked_applied;
            continue;
        }
        ++result.lost;
        if (!value.has_value() && actual.has_value()) {
            ++result.resurrected;
        }
    }

    // 3) 恢复后继续写、再重开：引擎不能“带着坏状态”继续工作。
    if (spec.verify_continuation) {
        const auto expected = snapshot;
        for (int index = 0; index < 3; ++index) {
            recovered->put("post-" + std::to_string(index),
                           "post-value-" + std::to_string(index));
        }
        recovered->close();
        recovered.reset();
        try {
            Engine again(directory.path(), spec.options);
            const auto after = again.dump();
            for (const auto& [key, value] : expected) {
                const auto it = after.find(key);
                const std::optional<std::string> actual =
                    it == after.end() ? std::nullopt : it->second;
                if (actual != value) {
                    result.passed = false;
                    result.note = "continuation lost " + key;
                    break;
                }
            }
            for (int index = 0; index < 3; ++index) {
                const auto expected_value =
                    std::optional<std::string>("post-value-" + std::to_string(index));
                if (again.get("post-" + std::to_string(index)) != expected_value) {
                    result.passed = false;
                    result.note = "continuation lost post-" + std::to_string(index);
                    break;
                }
            }
        } catch (const std::exception& error) {
            result.passed = false;
            result.note = std::string("continuation reopen threw: ") + error.what();
        }
    }

    if (result.phantom != 0 || result.bad_values != 0) {
        result.passed = false;
    }
    if (spec.strict && (result.lost != 0 || result.resurrected != 0)) {
        result.passed = false;
    }
    if (result.lost < spec.min_lost) {
        result.passed = false;
        result.note += " [期望至少丢 " + std::to_string(spec.min_lost) + " 条，实际 " +
                       std::to_string(result.lost) + " 条]";
    }
    if (result.lost > spec.max_lost) {
        result.passed = false;
        result.note += " [丢失 " + std::to_string(result.lost) + " 条，超出预期窗口 " +
                       std::to_string(spec.max_lost) + " 条]";
    }
    if (result.truncated < spec.min_truncated) {
        result.passed = false;
        result.note += " [期望至少截断 " + std::to_string(spec.min_truncated) + " 字节]";
    }
    if (result.replayed < spec.min_replayed) {
        result.passed = false;
        result.note += " [期望至少重放 " + std::to_string(spec.min_replayed) + " 条记录]";
    }
    return result;
}

}  // namespace arch::test
