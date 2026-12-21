#include "graph_scenarios.hpp"

#include "key_group_partitioner.hpp"
#include "pipeline_executor.hpp"
#include "stream_graph.hpp"

#include <iostream>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

}  // namespace

int runOperatorChainingScenario()
{
    StreamGraph graph;
    const int src = graph.addOperator("Source", 2);
    const int map = graph.addOperator("Map", 2);
    const int filter = graph.addOperator("Filter", 2);
    const int agg = graph.addOperator("Aggregate", 2);
    const int sink = graph.addOperator("Sink", 2);

    graph.connect(src, map, PartitionStrategy::Forward);
    graph.connect(map, filter, PartitionStrategy::Forward);
    graph.connect(filter, agg, PartitionStrategy::HashKeyBy);
    graph.connect(agg, sink, PartitionStrategy::Forward);

    KeyGroupPartitioner partitioner(128);
    PipelineExecutor executor(graph, partitioner);
    const auto& chains = executor.chains();

    require(chains.size() == 2, "expected 2 fused chains");
    require(chains[0].operator_ids.size() == 3, "chain 1 should fuse Source->Map->Filter");
    require(chains[1].operator_ids.size() == 2, "chain 2 should fuse Aggregate->Sink");

    const std::vector<StreamRecord> records = {
        {"user_a", 10, 0},
        {"user_b", 20, 1},
        {"user_c", 30, 0},
    };
    const ExecutionTrace trace = executor.execute(records);
    require(trace.in_chain_calls == 9, "expected 3 direct calls per record");
    require(trace.network_hops == 3, "expected exactly 1 network hop per record across keyBy");

    // Disabling chaining breaks the chain into separate tasks.
    StreamGraph unchained;
    const int u_src = unchained.addOperator("Source", 2, true);
    const int u_map = unchained.addOperator("Map", 2, false);
    const int u_flt = unchained.addOperator("Filter", 2, true);
    unchained.connect(u_src, u_map, PartitionStrategy::Forward);
    unchained.connect(u_map, u_flt, PartitionStrategy::Forward);
    require(unchained.compileChains().size() == 3, "disabled chaining must produce 3 chains");

    // Parallelism mismatch also prevents chaining.
    StreamGraph mismatched;
    const int m_src = mismatched.addOperator("Source", 2);
    const int m_map = mismatched.addOperator("Map", 4);
    mismatched.connect(m_src, m_map, PartitionStrategy::Forward);
    require(mismatched.compileChains().size() == 2, "parallelism mismatch must break chain");

    std::cout << "[day043 chaining] chains=" << chains.size()
              << " in_chain_calls=" << trace.in_chain_calls
              << " network_hops=" << trace.network_hops << "\n";
    return 0;
}

int runKeyGroupRoutingScenario()
{
    StreamGraph graph;
    const int src = graph.addOperator("Source", 2);
    const int agg = graph.addOperator("Aggregate", 4);
    graph.connect(src, agg, PartitionStrategy::HashKeyBy);

    KeyGroupPartitioner partitioner(128);
    PipelineExecutor executor(graph, partitioner);

    const std::vector<StreamRecord> records = {
        {"k1", 1, 0}, {"k1", 2, 1}, {"k1", 3, 0},
        {"k2", 1, 1}, {"k2", 2, 0},
        {"k3", 1, 0}, {"k3", 2, 1},
        {"k4", 1, 1}, {"k4", 2, 0},
    };
    const ExecutionTrace trace = executor.execute(records);

    std::unordered_map<std::string, int> key_to_group;
    std::unordered_map<std::string, int> key_to_subtask;
    for (const auto& rt : trace.routes) {
        require(rt.key_group >= 0 && rt.key_group < 128, "invalid key group");
        require(rt.target_subtask >= 0 && rt.target_subtask < 4, "invalid target subtask");
        if (key_to_group.count(rt.key) == 0) {
            key_to_group[rt.key] = rt.key_group;
            key_to_subtask[rt.key] = rt.target_subtask;
        } else {
            require(key_to_group[rt.key] == rt.key_group, "key group changed for same key");
            require(key_to_subtask[rt.key] == rt.target_subtask, "subtask changed for same key");
        }
    }

    std::cout << "[day043 key-routing] keys_verified=" << key_to_group.size()
              << " routes=" << trace.routes.size() << "\n";
    return 0;
}

int runRescaleAndRebalanceScenario()
{
    KeyGroupPartitioner partitioner(128);
    const std::vector<std::string> keys = {"alpha", "beta", "gamma", "delta", "epsilon"};
    for (const auto& key : keys) {
        const int kg_p2 = partitioner.keyGroupForKey(key);
        const int kg_p4 = partitioner.keyGroupForKey(key);
        require(kg_p2 == kg_p4, "key group must be invariant across rescale");
        const int st_p2 = partitioner.subtaskForKeyGroup(kg_p2, 2);
        const int st_p4 = partitioner.subtaskForKeyGroup(kg_p4, 4);
        require(st_p2 >= 0 && st_p2 < 2, "p=2 subtask out of bounds");
        require(st_p4 >= 0 && st_p4 < 4, "p=4 subtask out of bounds");
        // Scaling 2 -> 4 splits each old subtask into two contiguous child subtasks.
        require(st_p4 / 2 == st_p2, "rescaled subtask must preserve key-group range ownership");
    }

    StreamGraph rebalance_graph;
    const int src = rebalance_graph.addOperator("Source", 1);
    const int worker = rebalance_graph.addOperator("Worker", 4);
    rebalance_graph.connect(src, worker, PartitionStrategy::Rebalance);

    PipelineExecutor executor(rebalance_graph, partitioner);
    std::vector<StreamRecord> same_key_batch;
    for (int i = 0; i < 8; ++i) {
        same_key_batch.push_back({"hot_key", i, 0});
    }
    const ExecutionTrace trace = executor.execute(same_key_batch);
    std::set<int> hit_subtasks;
    for (const auto& rt : trace.routes) {
        hit_subtasks.insert(rt.target_subtask);
    }
    require(hit_subtasks.size() == 4, "rebalance should spread same key across all 4 subtasks");

    std::cout << "[day043 rescale-rebalance] rescale_keys=" << keys.size()
              << " rebalance_subtasks_hit=" << hit_subtasks.size() << "\n";
    return 0;
}

int runAllScenarios()
{
    if (runOperatorChainingScenario() != 0) return 1;
    if (runKeyGroupRoutingScenario() != 0) return 1;
    if (runRescaleAndRebalanceScenario() != 0) return 1;
    return 0;
}
