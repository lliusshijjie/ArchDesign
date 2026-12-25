// tests_scheduler.cpp
//
// 验证 Filter/Score 插件、优先级队列、Assume/Forget 乐观并发冲突回滚与抢占。

#include "test_support.hpp"

namespace archdesign::test {

namespace {
Node make_node(const std::string& name, const std::string& zone, std::int64_t cpu,
               std::int64_t mem) {
    Node n;
    n.name = name;
    n.zone = zone;
    n.allocatable = {cpu, mem};
    return n;
}
}  // namespace

void test_filter_resources_fit() {
    Node n = make_node("n1", "a", 1000, 1024);
    n.used = {700, 512};
    Pod ok;
    ok.requests = {300, 512};
    Pod too_big;
    too_big.requests = {400, 128};
    check(filter_resources_fit(ok, n).ok, "exact fit allowed");
    check(!filter_resources_fit(too_big, n).ok, "insufficient CPU rejected");
}

void test_filter_node_selector() {
    Node n = make_node("gpu1", "a", 4000, 8192);
    n.labels["gpu"] = "true";
    Pod p;
    p.node_selector["gpu"] = "true";
    check(filter_node_selector(p, n).ok, "selector matched");
    p.node_selector["tier"] = "gold";
    check(!filter_node_selector(p, n).ok, "missing label rejected");
}

void test_filter_taint_toleration() {
    Node n = make_node("dedicated", "a", 4000, 8192);
    n.taints.push_back(Taint{"role", "db", TaintEffect::NoSchedule});
    Pod p;
    check(!filter_taint_toleration(p, n).ok, "untolerated taint blocks pod");
    p.tolerations.push_back(Toleration{"role", "db", false});
    check(filter_taint_toleration(p, n).ok, "matching toleration allows pod");
}

void test_filter_pod_anti_affinity() {
    Node n = make_node("n1", "a", 4000, 8192);
    n.pods.push_back("web-1");
    Pod existing;
    existing.id = "web-1";
    existing.app_label = "web";
    std::map<std::string, Pod> pods = {{"web-1", existing}};

    Pod incoming;
    incoming.anti_affinity_app = "web";
    check(!filter_anti_affinity(incoming, n, pods).ok, "anti-affinity rejects co-located web pod");
}

void test_score_least_allocated() {
    Node empty = make_node("empty", "a", 1000, 1000);
    Node busy = make_node("busy", "a", 1000, 1000);
    busy.used = {700, 700};
    Pod p;
    p.requests = {100, 100};
    check(score_least_allocated(p, empty) > score_least_allocated(p, busy),
          "empty node scores higher");
}

void test_score_balanced_allocation() {
    Node n1 = make_node("n1", "a", 1000, 1000);
    n1.used = {400, 400};
    Node n2 = make_node("n2", "a", 1000, 1000);
    n2.used = {800, 100};
    Pod p;
    p.requests = {100, 100};
    check(score_balanced_allocation(p, n1) > score_balanced_allocation(p, n2),
          "balanced node scores higher");
}

void test_score_bin_packing_vs_spread() {
    ClusterCache cache;
    Node n1 = make_node("n1", "a", 1000, 1000);
    n1.used = {500, 500};
    Node n2 = make_node("n2", "a", 1000, 1000);
    cache.add_node(n1);
    cache.add_node(n2);

    ScorePluginConfig binpack{0.0, 1.0, 0.0, 0.0};
    KubeScheduler s_bin(cache, binpack);
    Pod p;
    p.id = "bp";
    p.requests = {200, 200};
    s_bin.enqueue(p);
    auto r = s_bin.schedule_one();
    check(r.has_value() && r->node_name == "n1", "bin-packing picks already loaded n1");
}

void test_priority_queue_ordering() {
    ClusterCache cache;
    cache.add_node(make_node("n1", "a", 4000, 4096));
    KubeScheduler sched(cache);

    Pod low{"low", 1, {100, 100}, {}, {}, "", "", ""};
    Pod high{"high", 100, {100, 100}, {}, {}, "", "", ""};
    Pod mid{"mid", 50, {100, 100}, {}, {}, "", "", ""};
    sched.enqueue(low);
    sched.enqueue(high);
    sched.enqueue(mid);

    check(sched.schedule_one()->pod_id == "high", "highest priority first");
    check(sched.schedule_one()->pod_id == "mid", "mid priority second");
    check(sched.schedule_one()->pod_id == "low", "lowest priority last");
}

void test_assume_pod_optimistic_cache() {
    ClusterCache cache;
    cache.add_node(make_node("n1", "a", 1000, 1000));
    Pod p{"p1", 1, {600, 600}, {}, {}, "", "", ""};
    check(cache.assume_pod(p, "n1"), "assumed in local cache");
    check(cache.cached_nodes().at("n1").used.cpu_milli == 600, "cache reflects assumed pod");
    check(cache.server_nodes().at("n1").used.cpu_milli == 0, "server untouched before bind");

    cache.forget_pod("p1");
    check(cache.cached_nodes().at("n1").used.cpu_milli == 0, "forget rolled back cache");
}

void test_optimistic_bind_conflict_rollback() {
    ClusterCache cache;
    cache.add_node(make_node("n1", "a", 1000, 1000));
    cache.add_node(make_node("n2", "b", 1000, 1000));
    KubeScheduler sched(cache);

    // 外部控制器抢先修改 n1，造成 informer cache 版本陈旧。
    cache.mutate_server_directly("n1", {900, 900});
    Pod p{"p1", 10, {500, 500}, {}, {}, "", "", ""};
    sched.enqueue(p);

    const auto first = sched.schedule_one();
    check(first.has_value() && first->status == ScheduleStatus::ConflictRetried,
          "stale resourceVersion detected and rolled back");
    check(sched.conflict_retries() == 1, "conflict retry counted");

    const auto second = sched.schedule_one();
    check(second.has_value() && second->status == ScheduleStatus::Scheduled &&
              second->node_name == "n2",
          "retried bind landed on healthy n2");
}

void test_preemption_evicts_lowest_priority() {
    ClusterCache cache;
    cache.add_node(make_node("n1", "a", 1000, 1000));
    KubeScheduler sched(cache);

    Pod low{"low", 1, {600, 600}, {}, {}, "", "", ""};
    Pod mid{"mid", 10, {400, 400}, {}, {}, "", "", ""};
    sched.enqueue(low);
    sched.enqueue(mid);
    (void)sched.schedule_all();

    Pod crit{"crit", 100, {600, 600}, {}, {}, "", "", ""};
    sched.enqueue(crit);
    const auto r = sched.schedule_one();
    check(r.has_value() && r->status == ScheduleStatus::PreemptedAndScheduled, "preempted");
    check(r->evicted_pods == std::vector<std::string>({"low"}), "evicted lowest priority pod");
    check(cache.server_pods().count("mid") == 1, "mid pod spared");
}

void test_preemption_respects_equal_priority() {
    ClusterCache cache;
    cache.add_node(make_node("n1", "a", 1000, 1000));
    KubeScheduler sched(cache);

    sched.enqueue(Pod{"p1", 50, {800, 800}, {}, {}, "", "", ""});
    (void)sched.schedule_one();
    sched.enqueue(Pod{"p2", 50, {800, 800}, {}, {}, "", "", ""});
    const auto r = sched.schedule_one();
    check(r->status == ScheduleStatus::Unschedulable, "cannot preempt equal priority pod");
}

void test_unschedulable_wakes_on_cluster_event() {
    ClusterCache cache;
    cache.add_node(make_node("n1", "a", 500, 500));
    KubeScheduler sched(cache);

    sched.enqueue(Pod{"big", 10, {2000, 2000}, {}, {}, "", "", ""});
    check(sched.schedule_one()->status == ScheduleStatus::Unschedulable, "queued unschedulable");
    check(sched.unschedulable_queue_size() == 1, "sitting in unschedulable queue");

    cache.add_node(make_node("big-node", "b", 4000, 4096));
    sched.on_cluster_event();
    const auto r = sched.schedule_one();
    check(r->status == ScheduleStatus::Scheduled && r->node_name == "big-node",
          "scheduled after cluster event wakeup");
}

void test_end_to_end() {
    ClusterCache cache;
    cache.add_node(make_node("n1", "zone-a", 2000, 2048));
    cache.add_node(make_node("n2", "zone-b", 2000, 2048));
    Node gpu = make_node("gpu1", "zone-c", 4000, 8192);
    gpu.labels["gpu"] = "true";
    gpu.taints.push_back(Taint{"nvidia.com/gpu", "present", TaintEffect::NoSchedule});
    cache.add_node(gpu);

    KubeScheduler sched(cache);
    Pod w1{"web-1", 10, {500, 512}, {}, {}, "web", "web", ""};
    Pod w2{"web-2", 10, {500, 512}, {}, {}, "web", "web", ""};
    Pod ml{"ml-1", 50, {2000, 4096}, {{"gpu", "true"}}, {{"nvidia.com/gpu", "", true}}, "ml", "", ""};
    sched.enqueue(w1);
    sched.enqueue(w2);
    sched.enqueue(ml);
    (void)sched.schedule_all();

    check(cache.server_pods().at("ml-1").assigned_node == "gpu1", "ml placed on tainted GPU node");
    check(cache.server_pods().at("web-1").assigned_node !=
              cache.server_pods().at("web-2").assigned_node,
          "web replicas spread across different nodes");
}

}  // namespace archdesign::test
