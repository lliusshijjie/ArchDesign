// resource_cgroup.hpp
//
// Day 54 模拟 Linux cgroup v2 CPU 带宽限流与内存 high/max 隔离。

#pragma once

#include <cstdint>

#include "common.hpp"

namespace archdesign {

class ResourceCgroup {
public:
    explicit ResourceCgroup(CgroupConfig config = {});

    bool consume_cpu(std::int64_t amount_us, Ms now_ms);
    MemAllocStatus alloc_memory(std::int64_t mb);
    void free_memory(std::int64_t mb);

    std::int64_t cpu_remaining_us() const { return cpu_remaining_us_; }
    std::int64_t memory_used_mb() const { return memory_used_mb_; }
    std::size_t cpu_throttled_count() const { return cpu_throttled_count_; }
    std::size_t high_pressure_count() const { return high_pressure_count_; }
    std::size_t oom_count() const { return oom_count_; }

private:
    void maybe_replenish(Ms now_ms);

    CgroupConfig cfg_;
    std::int64_t period_start_us_ = 0;
    bool initialized_ = false;
    std::int64_t cpu_remaining_us_ = 0;
    std::int64_t memory_used_mb_ = 0;
    std::size_t cpu_throttled_count_ = 0;
    std::size_t high_pressure_count_ = 0;
    std::size_t oom_count_ = 0;
};

}  // namespace archdesign
