// replicated_register.hpp
//
// Day 51 3 节点主备复制寄存器模拟（含可注入的旧主陈旧读 Bug 与 Quorum 修复版）。

#pragma once

#include <cstdint>
#include <vector>

#include "checker.hpp"
#include "common.hpp"
#include "sim_engine.hpp"

namespace archdesign {

struct SimulationReport {
    std::uint64_t seed = 0;
    bool inject_bug = false;
    std::vector<OpRecord> history;
    LinearizabilityResult check;
    std::uint64_t trace_digest = 0;
};

SimulationReport run_replicated_register_sim(std::uint64_t seed, bool inject_stale_read_bug);

}  // namespace archdesign
