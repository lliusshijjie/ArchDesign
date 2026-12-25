// common.hpp
//
// Day 54 多租户隔离核心数据结构。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using Ms = std::int64_t;
using TenantId = std::string;

struct QueuePacket {
    TenantId tenant;
    int id = 0;
    int cost = 1;
};

struct CgroupConfig {
    std::int64_t cpu_quota_us = 100000;
    std::int64_t cpu_period_us = 100000;
    std::int64_t memory_high_mb = 512;
    std::int64_t memory_max_mb = 1024;
};

enum class MemAllocStatus {
    Ok,
    HighPressure,
    OomKilled
};

struct TenantQuotaConfig {
    double guaranteed_rps = 10.0;
    double burst_tokens = 10.0;
    int max_inflight = 8;
};

enum class AdmissionStatus {
    AllowedGuaranteed,
    AllowedBorrowed,
    ThrottledQuota,
    ThrottledBulkhead
};

}  // namespace archdesign
