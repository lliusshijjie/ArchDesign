// common.hpp
//
// Day 50 配置中心核心数据结构。

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace archdesign {

using Ms = std::int64_t;
using Version = std::uint64_t;
using ConfigMap = std::map<std::string, std::string>;

struct ClientIdentity {
    std::string instance_id;
    std::map<std::string, std::string> labels;
};

struct CanaryRule {
    std::set<std::string> allow_instances;
    std::map<std::string, std::string> match_labels;
    int percentage = 0;  // 0..100
};

struct ConfigSnapshot {
    std::string ns;
    Version version = 0;
    ConfigMap values;
    bool is_canary = false;
    Ms published_at_ms = 0;
};

enum class PollStatus {
    Changed,
    NotModified,
    Pending,
    ServerUnavailable
};

struct PollResult {
    PollStatus status = PollStatus::NotModified;
    std::optional<ConfigSnapshot> snapshot;
    Ms responded_at_ms = 0;
};

using PollCallback = std::function<void(const PollResult&)>;

enum class DiffKind {
    Added,
    Modified,
    Removed
};

struct KeyDiff {
    std::string key;
    DiffKind kind = DiffKind::Modified;
    std::string old_value;
    std::string new_value;
};

inline std::uint64_t fnv1a_hash(const std::string& input) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : input) {
        hash ^= static_cast<std::uint64_t>(c);
        hash *= 1099511628211ULL;
    }
    return hash;
}

inline int stable_bucket_100(const std::string& ns, const std::string& instance_id) {
    return static_cast<int>(fnv1a_hash(ns + ":" + instance_id) % 100ULL);
}

inline bool canary_matches(const std::string& ns, const CanaryRule& rule,
                           const ClientIdentity& client) {
    if (rule.allow_instances.count(client.instance_id) > 0) {
        return true;
    }
    if (!rule.match_labels.empty()) {
        bool all_match = true;
        for (const auto& [k, v] : rule.match_labels) {
            auto it = client.labels.find(k);
            if (it == client.labels.end() || it->second != v) {
                all_match = false;
                break;
            }
        }
        if (all_match) {
            return true;
        }
    }
    if (rule.percentage > 0) {
        if (rule.percentage >= 100) {
            return true;
        }
        return stable_bucket_100(ns, client.instance_id) < rule.percentage;
    }
    return false;
}

}  // namespace archdesign
