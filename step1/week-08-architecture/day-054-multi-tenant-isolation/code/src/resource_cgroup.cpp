// resource_cgroup.cpp
//
// Day 54 ResourceCgroup 实现。

#include "resource_cgroup.hpp"

#include <algorithm>

namespace archdesign {

ResourceCgroup::ResourceCgroup(CgroupConfig config)
    : cfg_(config), cpu_remaining_us_(std::max<std::int64_t>(0, config.cpu_quota_us)) {}

void ResourceCgroup::maybe_replenish(Ms now_ms) {
    const std::int64_t now_us = now_ms * 1000;
    if (!initialized_) {
        initialized_ = true;
        period_start_us_ = now_us;
        cpu_remaining_us_ = cfg_.cpu_quota_us;
        return;
    }
    if (cfg_.cpu_period_us > 0 && now_us - period_start_us_ >= cfg_.cpu_period_us) {
        const std::int64_t periods = (now_us - period_start_us_) / cfg_.cpu_period_us;
        period_start_us_ += periods * cfg_.cpu_period_us;
        cpu_remaining_us_ = cfg_.cpu_quota_us;
    }
}

bool ResourceCgroup::consume_cpu(std::int64_t amount_us, Ms now_ms) {
    maybe_replenish(now_ms);
    if (amount_us <= 0) {
        return true;
    }
    if (amount_us > cpu_remaining_us_) {
        ++cpu_throttled_count_;
        return false;
    }
    cpu_remaining_us_ -= amount_us;
    return true;
}

MemAllocStatus ResourceCgroup::alloc_memory(std::int64_t mb) {
    if (mb <= 0) {
        return MemAllocStatus::Ok;
    }
    if (memory_used_mb_ + mb > cfg_.memory_max_mb) {
        ++oom_count_;
        return MemAllocStatus::OomKilled;
    }
    memory_used_mb_ += mb;
    if (memory_used_mb_ > cfg_.memory_high_mb) {
        ++high_pressure_count_;
        return MemAllocStatus::HighPressure;
    }
    return MemAllocStatus::Ok;
}

void ResourceCgroup::free_memory(std::int64_t mb) {
    if (mb <= 0) {
        return;
    }
    memory_used_mb_ = std::max<std::int64_t>(0, memory_used_mb_ - mb);
}

}  // namespace archdesign
