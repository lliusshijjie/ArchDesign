// common.hpp
//
// Day 56 架构模式工具箱核心数据结构。

#pragma once

#include <string>
#include <vector>

namespace archdesign {

enum class Category {
    Storage,
    Messaging,
    Caching,
    Coordination,
    Runtime,
    Observability,
    Architecture
};

struct PatternCard {
    std::string id;
    int day = 0;
    int week = 0;
    std::string name;
    Category category = Category::Architecture;
    std::string family;
    std::string summary;
    std::vector<std::string> tags;
    std::vector<std::string> depends_on;
};

struct SystemConstraints {
    std::string name;
    bool strong_consistency = false;
    bool multi_region_low_latency = false;
    bool high_throughput = false;
    bool multi_tenant = false;
    bool requires_retries = false;
    bool has_idempotency = true;
    bool requires_backpressure = true;
    bool requires_isolation = true;
    bool requires_dynamic_config = false;
    bool requires_observability = true;
    bool requires_payments_durability = false;
    bool requires_deterministic_testing = false;
    bool requires_sharding = false;
};

struct RecommendationReport {
    std::string system_name;
    std::vector<std::string> ordered_pattern_ids;
    std::vector<std::string> canonical_families;
    std::vector<std::string> warnings;
};

inline const char* category_name(Category c) {
    switch (c) {
        case Category::Storage: return "storage";
        case Category::Messaging: return "messaging";
        case Category::Caching: return "caching";
        case Category::Coordination: return "coordination";
        case Category::Runtime: return "runtime";
        case Category::Observability: return "observability";
        case Category::Architecture: return "architecture";
    }
    return "architecture";
}

}  // namespace archdesign
