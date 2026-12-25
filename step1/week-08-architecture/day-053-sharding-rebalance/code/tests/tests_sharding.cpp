// tests_sharding.cpp
//
// Day 53 分片与再平衡 14 项单元测试。

#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {

double std_dev_ratio(const std::map<std::string, int>& counts) {
    double sum = 0.0;
    for (const auto& [_, c] : counts) sum += static_cast<double>(c);
    const double mean = sum / static_cast<double>(counts.size());
    double var = 0.0;
    for (const auto& [_, c] : counts) {
        const double d = static_cast<double>(c) - mean;
        var += d * d;
    }
    return std::sqrt(var / static_cast<double>(counts.size())) / mean;
}

}  // namespace

void test_modulo_vs_consistent_hash_movement() {
    ConsistentHashRing ring(128);
    for (int i = 0; i < 4; ++i) ring.add_node("n" + std::to_string(i));

    constexpr int kKeys = 2000;
    std::vector<std::string> before_ch(kKeys);
    std::vector<int> before_mod(kKeys);
    for (int i = 0; i < kKeys; ++i) {
        const std::string k = "key-" + std::to_string(i);
        before_ch[i] = ring.locate(k);
        before_mod[i] = static_cast<int>(hash64(k) % 4ULL);
    }

    ring.add_node("n4");
    int ch_moved = 0, mod_moved = 0;
    for (int i = 0; i < kKeys; ++i) {
        const std::string k = "key-" + std::to_string(i);
        if (ring.locate(k) != before_ch[i]) ++ch_moved;
        if (static_cast<int>(hash64(k) % 5ULL) != before_mod[i]) ++mod_moved;
    }
    check(mod_moved > 1400, "modulo remaps >70% keys when expanding 4->5");
    check(ch_moved < 600, "consistent hash remaps roughly ~20% keys");
}

void test_virtual_nodes_improve_balance() {
    ConsistentHashRing single(1);
    ConsistentHashRing vnodes(128);
    for (int i = 0; i < 6; ++i) {
        single.add_node("n" + std::to_string(i));
        vnodes.add_node("n" + std::to_string(i));
    }

    std::map<std::string, int> c1, c128;
    for (int i = 0; i < 6000; ++i) {
        const std::string k = "user-" + std::to_string(i);
        ++c1[single.locate(k)];
        ++c128[vnodes.locate(k)];
    }
    check(std_dev_ratio(c128) < std_dev_ratio(c1), "vnodes reduce load skew");
    check(std_dev_ratio(c128) < 0.20, "128 vnodes keep std/mean < 20%");
}

void test_consistent_hash_distinct_replicas() {
    ConsistentHashRing ring(64);
    ring.add_node("a");
    ring.add_node("b");
    ring.add_node("c");

    auto r3 = ring.locate_n("order-123", 3);
    std::set<std::string> uniq(r3.begin(), r3.end());
    check(r3.size() == 3 && uniq.size() == 3, "3 distinct physical replicas returned");

    auto r5 = ring.locate_n("order-123", 5);
    check(r5.size() == 3, "replica list capped at physical node count");
}

void test_consistent_hash_remove_node_minimal_churn() {
    ConsistentHashRing ring(128);
    for (int i = 0; i < 4; ++i) ring.add_node("n" + std::to_string(i));

    constexpr int kKeys = 1000;
    std::vector<std::string> before(kKeys);
    for (int i = 0; i < kKeys; ++i) {
        before[i] = ring.locate("k" + std::to_string(i));
    }

    ring.remove_node("n2");
    for (int i = 0; i < kKeys; ++i) {
        const std::string after = ring.locate("k" + std::to_string(i));
        if (before[i] != "n2") {
            check(after == before[i], "non-removed node keys stay put");
        } else {
            check(after != "n2", "removed node keys reassigned");
        }
    }
}

void test_hash_tag_colocation() {
    check(extract_hash_tag("{user:42}:profile") == "user:42", "extracts hash tag");
    check(extract_hash_tag("plain_key") == "plain_key", "plain key unchanged");
    check(extract_hash_tag("{}:empty") == "{}:empty", "empty braces fallback");

    ConsistentHashRing ring(128);
    for (int i = 0; i < 5; ++i) ring.add_node("n" + std::to_string(i));
    check(ring.locate("{acct:99}:balance") == ring.locate("{acct:99}:ledger"),
          "keys sharing hash tag colocate on same node");

    SlotRouter router(256);
    check(router.slot_for("{acct:99}:balance") == router.slot_for("{acct:99}:ledger"),
          "slot router colocates hash tag keys");
}

void test_slot_balanced_assignment_and_rebalance() {
    SlotRouter router(256);
    router.assign_balanced({"a", "b", "c", "d"});
    auto dist = router.slot_distribution();
    check(dist["a"] == 64 && dist["b"] == 64 && dist["c"] == 64 && dist["d"] == 64,
          "initial balanced distribution");

    auto plan = router.plan_rebalance({"a", "b", "c", "d", "e"});
    check(!plan.empty(), "rebalance plan non-empty");
    std::size_t to_e = 0;
    for (const auto& item : plan) {
        if (item.to_node == "e") ++to_e;
    }
    check(to_e == 51 || to_e == 52, "new node receives ~1/5 of slots");
}

void test_slot_online_migration_zero_loss() {
    SlotRouter router(64);
    router.assign_balanced({"n1", "n2"});

    for (int i = 0; i < 200; ++i) {
        router.put("item-" + std::to_string(i), "val-" + std::to_string(i));
    }

    const SlotId slot = router.slot_for("item-7");
    const std::string src = router.owner_of(slot);
    const std::string dst = (src == "n1") ? "n2" : "n1";

    check(router.begin_migration(slot, dst), "migration started");
    check(router.complete_migration(slot), "migration completed");
    check(router.owner_of(slot) == dst, "slot ownership switched");
    check(router.total_keys() == 200, "zero key loss");

    for (int i = 0; i < 200; ++i) {
        auto r = router.get("item-" + std::to_string(i));
        check(r.found && r.value == "val-" + std::to_string(i), "every key readable");
    }
}

void test_slot_migration_redirects_migrated_key() {
    SlotRouter router(64);
    router.assign_balanced({"n1", "n2"});
    router.put("k-alpha", "v1");
    const SlotId slot = router.slot_for("k-alpha");
    const std::string dst = (router.owner_of(slot) == "n1") ? "n2" : "n1";

    router.begin_migration(slot, dst);
    auto before = router.get("k-alpha");
    check(before.found && !before.redirected, "served locally before key move");

    check(router.migrate_key("k-alpha"), "key moved");
    auto after = router.get("k-alpha");
    check(after.found && after.redirected && after.owner_node == dst,
          "migrated key redirects to target node");

    router.put("k-alpha", "v2");
    check(router.get("k-alpha").value == "v2", "write after move updates target");
    router.complete_migration(slot);
    check(!router.is_migrating(slot) && router.get("k-alpha").value == "v2",
          "final value preserved after completion");
}

void test_hotspot_detector_identifies_skew() {
    HotspotDetector det;
    for (int i = 0; i < 90; ++i) det.record("celebrity");
    for (int i = 0; i < 10; ++i) det.record("normal-" + std::to_string(i));

    auto hot = det.hot_keys(0.2);
    check(hot.size() == 1 && hot[0].key == "celebrity" && hot[0].share >= 0.89,
          "hotspot detector isolates skewed key");
}

void test_hot_key_salting_spreads_load() {
    ConsistentHashRing ring(128);
    for (int i = 0; i < 8; ++i) ring.add_node("n" + std::to_string(i));
    HotKeySalter salter(16);

    std::set<std::string> touched_nodes;
    for (std::uint64_t i = 0; i < 64; ++i) {
        touched_nodes.insert(ring.locate(salter.salted_key("flash-sale", i)));
    }
    check(touched_nodes.size() >= 4, "salting spreads single hot key across multiple shards");
}

void test_hot_key_scatter_gather_sum() {
    HotKeySalter salter(8);
    std::map<std::string, std::int64_t> counters;
    for (std::uint64_t i = 0; i < 100; ++i) {
        salter.increment(counters, "likes:post1", i, 3);
    }
    check(counters.size() == 8, "spread across 8 salted counters");
    check(salter.scatter_gather_sum(counters, "likes:post1") == 300,
          "scatter-gather yields exact total");
}

void test_range_shard_lookup_and_split() {
    RangeShardMap map;
    map.add_range("", "", "s0");
    check(map.locate("alice") == "s0" && map.locate("zoe") == "s0", "single range covers all");

    check(map.split_range("m", "s1"), "split at m");
    check(map.locate("alice") == "s0", "before split stays s0");
    check(map.locate("m") == "s1" && map.locate("zoe") == "s1", "at/after split moves to s1");
}

void test_range_shard_rebalance_after_split() {
    RangeShardMap map;
    map.add_range("a", "z", "s0");
    check(map.split_range("g", "s1"), "split 1");
    check(map.split_range("p", "s2"), "split 2");
    check(map.size() == 3, "3 contiguous ranges");
    check(map.locate("b") == "s0" && map.locate("k") == "s1" && map.locate("t") == "s2",
          "keys routed to split owners");
    check(!map.split_range("a", "bad"), "rejects split at boundary");
}

void test_end_to_end() {
    SlotRouter router(128);
    router.assign_balanced({"s0", "s1", "s2"});
    for (int i = 0; i < 300; ++i) {
        router.put("{tenant:" + std::to_string(i % 20) + "}:k" + std::to_string(i),
                   "v" + std::to_string(i));
    }

    auto plan = router.plan_rebalance({"s0", "s1", "s2", "s3"});
    for (const auto& step : plan) {
        router.begin_migration(step.slot, step.to_node);
        router.complete_migration(step.slot);
    }
    check(router.total_keys() == 300, "all 300 keys intact after cluster expansion");
    auto dist = router.slot_distribution();
    check(dist["s3"] == 32, "new node owns exactly 32/128 slots");

    for (int t = 0; t < 20; ++t) {
        const std::string tag = "{tenant:" + std::to_string(t) + "}";
        check(router.slot_for(tag + ":a") == router.slot_for(tag + ":b"),
              "tenant keys remain colocated after rebalance");
    }
}

}  // namespace archdesign::test
