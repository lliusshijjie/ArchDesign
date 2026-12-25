// slot_router.cpp
//
// Day 53 逻辑槽位路由与在线迁移实现。

#include "slot_router.hpp"

#include <algorithm>
#include <set>

namespace archdesign {

SlotRouter::SlotRouter(SlotId num_slots)
    : num_slots_(std::max<SlotId>(1, num_slots)), owners_(num_slots_) {}

SlotId SlotRouter::slot_for(std::string_view key) const {
    return static_cast<SlotId>(hash64(extract_hash_tag(key)) % static_cast<std::uint64_t>(num_slots_));
}

void SlotRouter::assign_balanced(const std::vector<std::string>& nodes) {
    if (nodes.empty()) {
        return;
    }
    for (SlotId s = 0; s < num_slots_; ++s) {
        owners_[s] = nodes[s % nodes.size()];
        node_stores_[owners_[s]];
    }
    migrating_.clear();
}

std::vector<MigrationPlanItem> SlotRouter::plan_rebalance(
    const std::vector<std::string>& target_nodes) const {
    std::vector<MigrationPlanItem> plan;
    if (target_nodes.empty()) {
        return plan;
    }

    std::set<std::string> target_set(target_nodes.begin(), target_nodes.end());
    std::map<std::string, std::vector<SlotId>> owned;
    for (const auto& n : target_nodes) {
        owned[n];
    }
    std::vector<SlotId> orphans;
    for (SlotId s = 0; s < num_slots_; ++s) {
        if (target_set.count(owners_[s]) > 0) {
            owned[owners_[s]].push_back(s);
        } else {
            orphans.push_back(s);
        }
    }

    const std::size_t base = num_slots_ / target_nodes.size();
    const std::size_t rem = num_slots_ % target_nodes.size();
    std::map<std::string, std::size_t> quota;
    for (std::size_t i = 0; i < target_nodes.size(); ++i) {
        quota[target_nodes[i]] = base + (i < rem ? 1 : 0);
    }

    std::vector<std::pair<SlotId, std::string>> surplus;
    for (auto& [node, slots] : owned) {
        while (slots.size() > quota[node]) {
            surplus.emplace_back(slots.back(), node);
            slots.pop_back();
        }
    }
    for (SlotId s : orphans) {
        surplus.emplace_back(s, owners_[s]);
    }

    std::size_t idx = 0;
    for (const auto& node : target_nodes) {
        while (owned[node].size() < quota[node] && idx < surplus.size()) {
            const auto& [slot, from_node] = surplus[idx++];
            plan.push_back(MigrationPlanItem{slot, from_node, node});
            owned[node].push_back(slot);
        }
    }
    return plan;
}

std::string SlotRouter::owner_of(SlotId slot) const {
    if (slot >= num_slots_) {
        return {};
    }
    return owners_[slot];
}

std::map<std::string, std::size_t> SlotRouter::slot_distribution() const {
    std::map<std::string, std::size_t> dist;
    for (const auto& owner : owners_) {
        ++dist[owner];
    }
    return dist;
}

void SlotRouter::put(const std::string& key, const std::string& value) {
    const SlotId s = slot_for(key);
    auto mit = migrating_.find(s);
    if (mit != migrating_.end()) {
        auto& dst_store = node_stores_[mit->second.to_node];
        if (dst_store.count(key) > 0) {
            dst_store[key] = value;
            return;
        }
        node_stores_[mit->second.from_node][key] = value;
        return;
    }
    node_stores_[owners_[s]][key] = value;
}

LookupResult SlotRouter::get(const std::string& key) const {
    const SlotId s = slot_for(key);
    auto mit = migrating_.find(s);
    if (mit != migrating_.end()) {
        auto dst_it = node_stores_.find(mit->second.to_node);
        if (dst_it != node_stores_.end()) {
            auto kit = dst_it->second.find(key);
            if (kit != dst_it->second.end()) {
                return {true, kit->second, mit->second.to_node, true};
            }
        }
        auto src_it = node_stores_.find(mit->second.from_node);
        if (src_it != node_stores_.end()) {
            auto kit = src_it->second.find(key);
            if (kit != src_it->second.end()) {
                return {true, kit->second, mit->second.from_node, false};
            }
        }
        return {false, {}, mit->second.from_node, false};
    }

    const std::string& owner = owners_[s];
    auto nit = node_stores_.find(owner);
    if (nit != node_stores_.end()) {
        auto kit = nit->second.find(key);
        if (kit != nit->second.end()) {
            return {true, kit->second, owner, false};
        }
    }
    return {false, {}, owner, false};
}

bool SlotRouter::begin_migration(SlotId slot, const std::string& to_node) {
    if (slot >= num_slots_ || owners_[slot] == to_node || migrating_.count(slot) > 0) {
        return false;
    }
    migrating_[slot] = MigrationState{owners_[slot], to_node};
    node_stores_[to_node];
    return true;
}

bool SlotRouter::migrate_key(const std::string& key) {
    const SlotId s = slot_for(key);
    auto mit = migrating_.find(s);
    if (mit == migrating_.end()) {
        return false;
    }
    auto& src = node_stores_[mit->second.from_node];
    auto kit = src.find(key);
    if (kit == src.end()) {
        return false;
    }
    node_stores_[mit->second.to_node][key] = std::move(kit->second);
    src.erase(kit);
    return true;
}

bool SlotRouter::complete_migration(SlotId slot) {
    auto mit = migrating_.find(slot);
    if (mit == migrating_.end()) {
        return false;
    }
    auto& src = node_stores_[mit->second.from_node];
    auto& dst = node_stores_[mit->second.to_node];
    for (auto it = src.begin(); it != src.end();) {
        if (slot_for(it->first) == slot) {
            dst[it->first] = std::move(it->second);
            it = src.erase(it);
        } else {
            ++it;
        }
    }
    owners_[slot] = mit->second.to_node;
    migrating_.erase(mit);
    return true;
}

bool SlotRouter::is_migrating(SlotId slot) const {
    return migrating_.count(slot) > 0;
}

std::size_t SlotRouter::total_keys() const {
    std::size_t total = 0;
    for (const auto& [_, store] : node_stores_) {
        total += store.size();
    }
    return total;
}

}  // namespace archdesign
