// slot_router.hpp
//
// Day 53 逻辑槽位路由器（Slot Routing）与双态无损在线迁移。

#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common.hpp"

namespace archdesign {

struct LookupResult {
    bool found = false;
    std::string value;
    std::string owner_node;
    bool redirected = false;
};

class SlotRouter {
public:
    explicit SlotRouter(SlotId num_slots = 256);

    SlotId num_slots() const { return num_slots_; }
    SlotId slot_for(std::string_view key) const;

    void assign_balanced(const std::vector<std::string>& nodes);
    std::vector<MigrationPlanItem> plan_rebalance(const std::vector<std::string>& target_nodes) const;

    std::string owner_of(SlotId slot) const;
    std::map<std::string, std::size_t> slot_distribution() const;

    void put(const std::string& key, const std::string& value);
    LookupResult get(const std::string& key) const;

    bool begin_migration(SlotId slot, const std::string& to_node);
    bool migrate_key(const std::string& key);
    bool complete_migration(SlotId slot);
    bool is_migrating(SlotId slot) const;

    std::size_t total_keys() const;

private:
    struct MigrationState {
        std::string from_node;
        std::string to_node;
    };

    SlotId num_slots_ = 256;
    std::vector<std::string> owners_;
    std::map<SlotId, MigrationState> migrating_;
    std::map<std::string, std::map<std::string, std::string>> node_stores_;
};

}  // namespace archdesign
