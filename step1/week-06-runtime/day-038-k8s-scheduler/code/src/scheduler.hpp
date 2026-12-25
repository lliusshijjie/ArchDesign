// scheduler.hpp
//
// K8s 调度周期实现：优先级队列、Filter、Score、Assume/Bind 乐观并发回滚与 Preemption。

#pragma once

#include <cstdint>
#include <optional>
#include <queue>
#include <string>
#include <vector>

#include "cluster_cache.hpp"
#include "plugins.hpp"

namespace archdesign {

class KubeScheduler {
public:
    KubeScheduler(ClusterCache& cache, ScorePluginConfig score_cfg = {});

    void enqueue(Pod pod);
    void on_cluster_event();
    std::optional<ScheduleOutcome> schedule_one();
    std::vector<ScheduleOutcome> schedule_all();

    std::size_t active_queue_size() const;
    std::size_t unschedulable_queue_size() const;
    std::uint64_t conflict_retries() const;
    std::uint64_t preemption_count() const;

private:
    struct QueuedPod {
        std::uint64_t seq = 0;
        Pod pod;
    };

    struct PodCompare {
        bool operator()(const QueuedPod& a, const QueuedPod& b) const {
            if (a.pod.priority != b.pod.priority) return a.pod.priority < b.pod.priority;
            return a.seq > b.seq;
        }
    };

    struct PreemptionPlan {
        bool found = false;
        std::string node_name;
        int max_victim_priority = 0;
        std::vector<std::string> victims;
    };

    PreemptionPlan find_preemption(const Pod& pod) const;

    ClusterCache& cache_;
    ScorePluginConfig score_cfg_;
    std::uint64_t next_seq_ = 0;
    std::priority_queue<QueuedPod, std::vector<QueuedPod>, PodCompare> active_q_;
    std::vector<Pod> unschedulable_q_;
    std::uint64_t conflict_retries_ = 0;
    std::uint64_t preemption_count_ = 0;
};

}  // namespace archdesign
