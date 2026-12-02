#pragma once

#include "engine.hpp"
#include "test_support.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace arch::test {

enum class Damage {
    None,
    TornHeader,    // WAL 尾部只写了半条记录头
    GarbageTail,   // WAL 尾部是纯垃圾
    MidFileFlip,   // WAL 中间一个字节翻转
    SstFlip,       // 已落盘的 SST 中间一个字节翻转
};

struct Spec {
    std::string group;
    std::string id;
    std::string name;
    Engine::Options options;
    Workload workload;
    std::string crash_point;
    int occurrence = 1;
    bool power_loss_at_end = false;
    bool close_cleanly = false;
    bool strict = true;              // 要求“确认过的写入一条都不少”
    bool expect_corruption = false;  // 期望恢复时检测到损坏并拒绝启动
    bool verify_continuation = true;
    Damage damage = Damage::None;
    std::uint64_t min_lost = 0;
    std::uint64_t max_lost = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t min_truncated = 0;
    std::uint64_t min_replayed = 0;
    std::string note;
};

struct Result {
    std::string id;
    std::string name;
    std::string point;
    int occurrence = 1;
    std::uint64_t acked = 0;
    std::uint64_t present = 0;
    std::uint64_t lost = 0;
    std::uint64_t unacked_applied = 0;
    std::uint64_t resurrected = 0;
    std::uint64_t phantom = 0;
    std::uint64_t bad_values = 0;
    std::uint64_t truncated = 0;
    std::uint64_t replayed = 0;
    std::uint64_t fsyncs = 0;
    std::uint64_t flushes = 0;
    std::uint64_t compactions = 0;
    std::size_t ssts = 0;
    double recovery_ms = 0.0;
    bool crashed = false;
    bool corruption_detected = false;
    bool passed = true;
    std::string note;
};

std::vector<Spec> build_scenarios();
Result execute(const Spec& spec);
void print_group(const std::string& title);
void print_result(const Result& result);

}  // namespace arch::test
