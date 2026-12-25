// common.hpp
//
// Kubernetes Scheduler 最小类型：Resources、Taint/Toleration、Node、Pod 与调度结果。

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace archdesign {

struct Resources {
    std::int64_t cpu_milli = 0;
    std::int64_t memory_mb = 0;

    bool fits(const Resources& req) const {
        return cpu_milli >= req.cpu_milli && memory_mb >= req.memory_mb;
    }
    Resources operator+(const Resources& o) const {
        return {cpu_milli + o.cpu_milli, memory_mb + o.memory_mb};
    }
    Resources operator-(const Resources& o) const {
        return {cpu_milli - o.cpu_milli, memory_mb - o.memory_mb};
    }
};

enum class TaintEffect {
    NoSchedule,
    PreferNoSchedule
};

struct Taint {
    std::string key;
    std::string value;
    TaintEffect effect = TaintEffect::NoSchedule;
};

struct Toleration {
    std::string key;
    std::string value;
    bool match_any_value = false;
};

struct Node {
    std::string name;
    std::string zone = "zone-a";
    Resources allocatable;
    Resources used;
    std::map<std::string, std::string> labels;
    std::vector<Taint> taints;
    std::vector<std::string> pods;
    std::uint64_t resource_version = 1;

    Resources free_resources() const { return allocatable - used; }
};

struct Pod {
    std::string id;
    int priority = 0;
    Resources requests;
    std::map<std::string, std::string> node_selector;
    std::vector<Toleration> tolerations;
    std::string app_label;
    std::string anti_affinity_app;
    std::string assigned_node;
};

enum class BindResult {
    Ok,
    VersionConflict,
    InsufficientResources,
    NodeNotFound
};

enum class ScheduleStatus {
    Scheduled,
    PreemptedAndScheduled,
    Unschedulable,
    ConflictRetried
};

struct ScheduleOutcome {
    ScheduleStatus status = ScheduleStatus::Unschedulable;
    std::string pod_id;
    std::string node_name;
    std::vector<std::string> evicted_pods;
    std::string reason;
};

}  // namespace archdesign
