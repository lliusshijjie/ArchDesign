// trigger_store.hpp
//
// 分布式触发槽位表：以 (job_id, scheduled_min) 为唯一键去重，支持租约接管与 fencing。

#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>

#include "common.hpp"

namespace archdesign {

class TriggerStore {
public:
    std::optional<JobRun> claim_slot(const std::string& job_id, EpochMin scheduled_min,
                                     const std::string& owner, EpochMin lease_ttl_min,
                                     EpochMin now_min);
    bool renew_lease(const std::string& job_id, EpochMin scheduled_min, const std::string& owner,
                     FencingToken token, EpochMin lease_ttl_min, EpochMin now_min);
    bool complete_run(const std::string& job_id, EpochMin scheduled_min, const std::string& owner,
                      FencingToken token);
    void cancel_active_runs(const std::string& job_id);
    bool has_active_run(const std::string& job_id, EpochMin now_min) const;
    std::optional<JobRun> get_run(const std::string& job_id, EpochMin scheduled_min) const;

    std::size_t slot_count() const;

private:
    using SlotKey = std::pair<std::string, EpochMin>;

    FencingToken next_token_ = 1;
    std::map<SlotKey, JobRun> slots_;
};

}  // namespace archdesign
