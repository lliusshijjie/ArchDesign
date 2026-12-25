#include "scheduler.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

KubeScheduler::KubeScheduler(ClusterCache& cache, ScorePluginConfig score_cfg)
    : cache_(cache), score_cfg_(score_cfg) {}

void KubeScheduler::enqueue(Pod pod) { active_q_.push(QueuedPod{next_seq_++, std::move(pod)}); }

void KubeScheduler::on_cluster_event() {
    for (auto& pod : unschedulable_q_) {
        enqueue(std::move(pod));
    }
    unschedulable_q_.clear();
}

std::optional<ScheduleOutcome> KubeScheduler::schedule_one() {
    if (active_q_.empty()) return std::nullopt;
    Pod pod = active_q_.top().pod;
    active_q_.pop();

    const auto& nodes = cache_.cached_nodes();
    const auto& pods = cache_.cached_pods();

    // 1. Filter 阶段
    std::vector<std::string> feasible;
    for (const auto& [name, node] : nodes) {
        if (run_all_filters(pod, node, pods).ok) feasible.push_back(name);
    }

    // 2. Score 阶段
    if (!feasible.empty()) {
        std::string best_node = feasible.front();
        double best_score = score_node(pod, nodes.at(best_node), nodes, pods, score_cfg_);
        for (std::size_t i = 1; i < feasible.size(); ++i) {
            const double s = score_node(pod, nodes.at(feasible[i]), nodes, pods, score_cfg_);
            if (s > best_score || (s == best_score && feasible[i] < best_node)) {
                best_score = s;
                best_node = feasible[i];
            }
        }

        const std::uint64_t expected_ver = nodes.at(best_node).resource_version;
        if (cache_.assume_pod(pod, best_node)) {
            const BindResult br = cache_.try_bind(pod, best_node, expected_ver);
            if (br == BindResult::Ok) {
                return ScheduleOutcome{ScheduleStatus::Scheduled, pod.id, best_node, {}, ""};
            }
            // 乐观并发冲突：回滚 Assume 缓存、同步 Informer、重新入队。
            cache_.forget_pod(pod.id);
            cache_.sync_informer();
            ++conflict_retries_;
            enqueue(pod);
            return ScheduleOutcome{ScheduleStatus::ConflictRetried, pod.id, best_node, {},
                                   "optimistic bind conflict"};
        }
    }

    // 3. Preemption 阶段（仅抢占严格低于当前 Pod 优先级的 Pod）
    const PreemptionPlan plan = find_preemption(pod);
    if (plan.found) {
        for (const std::string& victim_id : plan.victims) {
            (void)cache_.evict_pod(victim_id);
        }
        const std::uint64_t ver = cache_.cached_nodes().at(plan.node_name).resource_version;
        const BindResult br = cache_.try_bind(pod, plan.node_name, ver);
        if (br == BindResult::Ok) {
            ++preemption_count_;
            return ScheduleOutcome{ScheduleStatus::PreemptedAndScheduled, pod.id, plan.node_name,
                                   plan.victims, "preempted lower priority pods"};
        }
    }

    unschedulable_q_.push_back(pod);
    return ScheduleOutcome{ScheduleStatus::Unschedulable, pod.id, "", {}, "no feasible node"};
}

std::vector<ScheduleOutcome> KubeScheduler::schedule_all() {
    std::vector<ScheduleOutcome> out;
    const std::size_t guard = active_q_.size() * 4 + 16;
    std::size_t steps = 0;
    while (!active_q_.empty() && steps < guard) {
        auto r = schedule_one();
        if (r.has_value()) out.push_back(*r);
        ++steps;
    }
    return out;
}

KubeScheduler::PreemptionPlan KubeScheduler::find_preemption(const Pod& pod) const {
    PreemptionPlan best;
    const auto& nodes = cache_.cached_nodes();
    const auto& pods = cache_.cached_pods();

    for (const auto& [name, node] : nodes) {
        if (!run_static_filters(pod, node).ok) continue;

        // 收集所有优先级严格低于 pod.priority 的候选牺牲者（按优先级升序）。
        std::vector<const Pod*> candidates;
        for (const std::string& pid : node.pods) {
            auto it = pods.find(pid);
            if (it != pods.end() && it->second.priority < pod.priority) {
                candidates.push_back(&it->second);
            }
        }
        std::sort(candidates.begin(), candidates.end(), [](const Pod* a, const Pod* b) {
            if (a->priority != b->priority) return a->priority < b->priority;
            return a->id < b->id;
        });

        // 在副本上模拟驱逐，绝不污染真实节点状态。
        Node sim = node;
        std::map<std::string, Pod> sim_pods = pods;
        std::vector<std::string> victims;
        int max_victim_prio = 0;
        bool fits = false;
        for (const Pod* v : candidates) {
            sim.used = sim.used - v->requests;
            auto& np = sim.pods;
            np.erase(std::remove(np.begin(), np.end(), v->id), np.end());
            sim_pods.erase(v->id);
            victims.push_back(v->id);
            max_victim_prio = std::max(max_victim_prio, v->priority);
            if (run_all_filters(pod, sim, sim_pods).ok) {
                fits = true;
                break;
            }
        }
        if (!fits) continue;

        // 选择最高被驱逐优先级最低、数量最少的方案。
        if (!best.found || max_victim_prio < best.max_victim_priority ||
            (max_victim_prio == best.max_victim_priority && victims.size() < best.victims.size()) ||
            (max_victim_prio == best.max_victim_priority && victims.size() == best.victims.size() &&
             name < best.node_name)) {
            best.found = true;
            best.node_name = name;
            best.max_victim_priority = max_victim_prio;
            best.victims = std::move(victims);
        }
    }
    return best;
}

std::size_t KubeScheduler::active_queue_size() const { return active_q_.size(); }
std::size_t KubeScheduler::unschedulable_queue_size() const { return unschedulable_q_.size(); }
std::uint64_t KubeScheduler::conflict_retries() const { return conflict_retries_; }
std::uint64_t KubeScheduler::preemption_count() const { return preemption_count_; }

}  // namespace archdesign
