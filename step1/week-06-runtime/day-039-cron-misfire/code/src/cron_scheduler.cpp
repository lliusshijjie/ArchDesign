#include "cron_scheduler.hpp"

#include <utility>

namespace archdesign {

CronScheduler::CronScheduler(std::string node_id, TriggerStore& store)
    : node_id_(std::move(node_id)), store_(store) {}

bool CronScheduler::register_job(const JobSpec& spec, EpochMin start_min) {
    auto parsed = CronExpr::parse(spec.cron_expr);
    if (!parsed.has_value()) return false;
    jobs_.insert_or_assign(spec.id, RegisteredJob{spec, *parsed, start_min});
    return true;
}

std::vector<JobRun> CronScheduler::tick(EpochMin now_min) {
    std::vector<JobRun> claimed;
    for (auto& [id, job] : jobs_) {
        if (now_min <= job.last_evaluated_min) continue;
        const std::vector<EpochMin> due =
            job.expr.fire_times_between(job.last_evaluated_min, now_min, job.spec.max_catchup);
        job.last_evaluated_min = now_min;
        if (due.empty()) continue;

        std::vector<EpochMin> to_fire;
        if (due.size() == 1 && (now_min - due.front()) <= job.spec.misfire_threshold_min) {
            to_fire.push_back(due.front());
        } else {
            // 按 MisfirePolicy 决定补跑全部、合并一次或跳过。
            switch (job.spec.misfire_policy) {
                case MisfirePolicy::Ignore:
                    to_fire = due;
                    break;
                case MisfirePolicy::FireOnceNow:
                    to_fire.push_back(due.back());
                    break;
                case MisfirePolicy::DoNothing:
                    // 若最后一个触发点仍在 misfire 阈值内，则正常触发最后一个。
                    if ((now_min - due.back()) <= job.spec.misfire_threshold_min) {
                        to_fire.push_back(due.back());
                    }
                    break;
            }
        }

        for (EpochMin sched_min : to_fire) {
            if (job.spec.starting_deadline_min > 0 &&
                (now_min - sched_min) > job.spec.starting_deadline_min) {
                continue;
            }
            if (job.spec.concurrency_policy == ConcurrencyPolicy::Forbid &&
                store_.has_active_run(job.spec.id, now_min)) {
                continue;
            }
            if (job.spec.concurrency_policy == ConcurrencyPolicy::Replace) {
                store_.cancel_active_runs(job.spec.id);
            }
            auto run =
                store_.claim_slot(job.spec.id, sched_min, node_id_, job.spec.lease_ttl_min, now_min);
            if (run.has_value()) claimed.push_back(*run);
        }
    }
    return claimed;
}

bool CronScheduler::renew(const JobRun& run, EpochMin lease_ttl_min, EpochMin now_min) {
    return store_.renew_lease(run.job_id, run.scheduled_min, node_id_, run.fencing_token,
                              lease_ttl_min, now_min);
}

bool CronScheduler::complete(const JobRun& run) {
    return store_.complete_run(run.job_id, run.scheduled_min, node_id_, run.fencing_token);
}

}  // namespace archdesign
