#include "trigger_store.hpp"

namespace archdesign {

std::optional<JobRun> TriggerStore::claim_slot(const std::string& job_id, EpochMin scheduled_min,
                                               const std::string& owner, EpochMin lease_ttl_min,
                                               EpochMin now_min) {
    const SlotKey key{job_id, scheduled_min};
    auto it = slots_.find(key);
    if (it == slots_.end()) {
        JobRun run;
        run.job_id = job_id;
        run.scheduled_min = scheduled_min;
        run.owner = owner;
        run.fencing_token = next_token_++;
        run.attempt = 1;
        run.lease_until_min = now_min + lease_ttl_min;
        run.state = RunState::Running;
        slots_.emplace(key, run);
        return run;
    }

    JobRun& existing = it->second;
    // 已完成或已取消，或租约未过期时拒绝重复抢占。
    if (existing.state != RunState::Running || now_min < existing.lease_until_min) {
        return std::nullopt;
    }

    // 租约过期：接管并递增 attempt 与 fencing_token。
    existing.owner = owner;
    existing.fencing_token = next_token_++;
    ++existing.attempt;
    existing.lease_until_min = now_min + lease_ttl_min;
    return existing;
}

bool TriggerStore::renew_lease(const std::string& job_id, EpochMin scheduled_min,
                               const std::string& owner, FencingToken token,
                               EpochMin lease_ttl_min, EpochMin now_min) {
    auto it = slots_.find(SlotKey{job_id, scheduled_min});
    if (it == slots_.end()) return false;
    JobRun& run = it->second;
    if (run.state != RunState::Running || run.owner != owner || run.fencing_token != token) {
        return false;
    }
    run.lease_until_min = now_min + lease_ttl_min;
    return true;
}

bool TriggerStore::complete_run(const std::string& job_id, EpochMin scheduled_min,
                                const std::string& owner, FencingToken token) {
    auto it = slots_.find(SlotKey{job_id, scheduled_min});
    if (it == slots_.end()) return false;
    JobRun& run = it->second;
    if (run.state != RunState::Running || run.owner != owner || run.fencing_token != token) {
        return false;
    }
    run.state = RunState::Succeeded;
    return true;
}

void TriggerStore::cancel_active_runs(const std::string& job_id) {
    for (auto& [key, run] : slots_) {
        if (key.first == job_id && run.state == RunState::Running) {
            run.state = RunState::Cancelled;
        }
    }
}

bool TriggerStore::has_active_run(const std::string& job_id, EpochMin now_min) const {
    for (const auto& [key, run] : slots_) {
        if (key.first == job_id && run.state == RunState::Running && now_min < run.lease_until_min) {
            return true;
        }
    }
    return false;
}

std::optional<JobRun> TriggerStore::get_run(const std::string& job_id,
                                            EpochMin scheduled_min) const {
    auto it = slots_.find(SlotKey{job_id, scheduled_min});
    if (it == slots_.end()) return std::nullopt;
    return it->second;
}

std::size_t TriggerStore::slot_count() const { return slots_.size(); }

}  // namespace archdesign
