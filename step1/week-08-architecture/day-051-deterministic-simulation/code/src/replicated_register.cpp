// replicated_register.cpp
//
// Day 51 3 节点复制寄存器确定性故障模拟实现。

#include "replicated_register.hpp"

#include <algorithm>
#include <array>

namespace archdesign {

namespace {

std::uint64_t hash_mix(std::uint64_t h, std::uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

struct NodeState {
    int term = 1;
    int value = 0;
    bool is_leader = false;
};

}  // namespace

SimulationReport run_replicated_register_sim(std::uint64_t seed, bool inject_stale_read_bug) {
    SimEngine engine(seed);
    NetConfig net_cfg;
    net_cfg.min_delay_ms = 1;
    net_cfg.max_delay_ms = 6;
    net_cfg.drop_rate = 0.05;
    net_cfg.dup_rate = 0.05;
    SimNetwork net(engine, net_cfg);

    std::array<NodeState, 3> nodes;
    nodes[0].is_leader = true;

    std::uint64_t digest = seed;
    std::vector<OpRecord> history;
    int next_op_id = 1;
    int next_write_val = 10;

    auto can_reach_quorum = [&](NodeId id) -> bool {
        int reachable = 1;
        for (NodeId peer = 0; peer < 3; ++peer) {
            if (peer == id) continue;
            if (!net.is_blocked(id, peer) && !net.is_blocked(peer, id)) {
                ++reachable;
            }
        }
        return reachable >= 2;
    };

    auto highest_live_leader = [&]() -> NodeId {
        NodeId best = -1;
        int best_term = -1;
        for (NodeId i = 0; i < 3; ++i) {
            if (nodes[i].is_leader && can_reach_quorum(i) && nodes[i].term > best_term) {
                best_term = nodes[i].term;
                best = i;
            }
        }
        return best;
    };

    const NodeId old_leader = 0;
    const NodeId new_leader = 1;

    // 选择分区窗口与故障转移时刻。
    const Ms part_start = 20 + engine.rand_range(0, 15);
    const Ms failover_at = part_start + 8 + engine.rand_range(0, 10);
    const Ms heal_at = failover_at + 35 + engine.rand_range(0, 15);

    engine.schedule_at(part_start, [&]() {
        net.isolate(old_leader, {0, 1, 2});
        digest = hash_mix(digest, static_cast<std::uint64_t>(part_start));
    });

    engine.schedule_at(failover_at, [&]() {
        // 新主从多数派同步当前最新已提交值并提升 term。
        const int synced_val = std::max(nodes[1].value, nodes[2].value);
        nodes[1].term = nodes[0].term + 1;
        nodes[2].term = nodes[1].term;
        nodes[1].value = synced_val;
        nodes[2].value = synced_val;
        nodes[1].is_leader = true;
        digest = hash_mix(digest, static_cast<std::uint64_t>(nodes[1].term));
    });

    engine.schedule_at(heal_at, [&]() {
        net.heal_all();
        if (nodes[0].term < nodes[1].term) {
            nodes[0].is_leader = false;
            nodes[0].term = nodes[1].term;
            nodes[0].value = nodes[1].value;
        }
        digest = hash_mix(digest, static_cast<std::uint64_t>(heal_at));
    });

    // 通过模拟网络产生背景心跳流量以驱动 seed 相关的乱序/丢包路径。
    for (int i = 0; i < 3; ++i) {
        net.register_node(i, [&](NodeId from, const std::string& msg) {
            digest = hash_mix(digest, static_cast<std::uint64_t>(from) + msg.size());
        });
    }

    auto issue_write = [&](Ms start_ms, int val) {
        engine.schedule_at(start_ms, [&, start_ms, val]() {
            net.send(0, 1, "w");
            NodeId leader = highest_live_leader();
            if (leader < 0) return;
            // 写入复制到多数派节点。
            for (NodeId peer = 0; peer < 3; ++peer) {
                if (peer == leader ||
                    (!net.is_blocked(leader, peer) && !net.is_blocked(peer, leader))) {
                    nodes[peer].value = val;
                    nodes[peer].term = std::max(nodes[peer].term, nodes[leader].term);
                }
            }
            const Ms end_ms = start_ms + engine.rand_range(2, 6);
            history.push_back(OpRecord{next_op_id++, OpKind::Write, val, 0, start_ms, end_ms});
            digest = hash_mix(digest, static_cast<std::uint64_t>(val * 31 + end_ms));
        });
    };

    auto issue_read = [&](Ms start_ms, NodeId preferred_node) {
        engine.schedule_at(start_ms, [&, start_ms, preferred_node]() {
            net.send(preferred_node, 2, "r");
            const Ms end_ms = start_ms + engine.rand_range(1, 5);
            if (nodes[preferred_node].is_leader && inject_stale_read_bug) {
                // Bug：旧主在失去多数派确认的情况下直接本地读返回陈旧值。
                const int val = nodes[preferred_node].value;
                history.push_back(OpRecord{next_op_id++, OpKind::Read, 0, val, start_ms, end_ms});
                digest = hash_mix(digest, static_cast<std::uint64_t>(val * 17 + end_ms));
                return;
            }
            // 修复版：读请求必须经过具备多数派确认（Quorum Read / Lease）的现任主节点。
            NodeId target = preferred_node;
            if (!nodes[target].is_leader || !can_reach_quorum(target)) {
                target = highest_live_leader();
            }
            if (target < 0) return;
            const int val = nodes[target].value;
            history.push_back(OpRecord{next_op_id++, OpKind::Read, 0, val, start_ms, end_ms});
            digest = hash_mix(digest, static_cast<std::uint64_t>(val * 13 + end_ms));
        });
    };

    // 安排一小组读写操作（<= 14 个），确保覆盖分区前/中/后的故障转移窗口。
    issue_write(2, next_write_val++);
    issue_read(10, old_leader);

    issue_write(failover_at + 6, next_write_val++);
    issue_read(failover_at + 14, new_leader);

    // 某些 seed 下客户端仍将读请求发往尚未感知失联的旧主节点。
    const bool hit_old_leader = (engine.rand_range(0, 1) == 1) || (seed % 3 == 0);
    issue_read(failover_at + 20, hit_old_leader ? old_leader : new_leader);

    issue_write(heal_at + 4, next_write_val++);
    issue_read(heal_at + 12, 2);

    for (int i = 0; i < 4; ++i) {
        const Ms t = failover_at + 24 + i * 3;
        if (engine.rand_range(0, 1) == 0) {
            issue_read(t, static_cast<NodeId>(engine.rand_range(0, 2)));
        } else {
            issue_write(t, next_write_val++);
        }
    }

    engine.run_all();

    LinearizabilityChecker checker;
    auto check_res = checker.check(history, 0);
    return SimulationReport{seed, inject_stale_read_bug, std::move(history), std::move(check_res),
                            digest};
}

}  // namespace archdesign
