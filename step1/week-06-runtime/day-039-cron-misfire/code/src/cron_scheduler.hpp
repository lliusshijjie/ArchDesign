// cron_scheduler.hpp
//
// 分布式 Cron 调度节点：支持 Misfire 策略、startingDeadline、并发控制与租约去重。

#pragma once

#include <map>
#include <string>
#include <vector>

#include "common.hpp"
#include "cron_expr.hpp"
#include "trigger_store.hpp"

namespace archdesign {

class CronScheduler {
public:
    CronScheduler(std::string node_id, TriggerStore& store);

    bool register_job(const JobSpec& spec, EpochMin start_min);
    std::vector<JobRun> tick(EpochMin now_min);

    bool renew(const JobRun& run, EpochMin lease_ttl_min, EpochMin now_min);
    bool complete(const JobRun& run);

private:
    struct RegisteredJob {
        JobSpec spec;
        CronExpr expr;
        EpochMin last_evaluated_min = 0;
    };

    std::string node_id_;
    TriggerStore& store_;
    std::map<std::string, RegisteredJob> jobs_;
};

}  // namespace archdesign
