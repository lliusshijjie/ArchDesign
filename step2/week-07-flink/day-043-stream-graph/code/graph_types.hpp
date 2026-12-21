#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum class PartitionStrategy {
    Forward,
    HashKeyBy,
    Rebalance
};

struct OperatorNode {
    int id = 0;
    std::string name;
    int parallelism = 1;
    bool chaining_enabled = true;
    std::string slot_sharing_group = "default";
};

struct StreamEdge {
    int from_id = 0;
    int to_id = 0;
    PartitionStrategy strategy = PartitionStrategy::Forward;
};

struct OperatorChain {
    int chain_id = 0;
    std::vector<int> operator_ids;
    int parallelism = 1;
    std::string slot_sharing_group = "default";
};

struct StreamRecord {
    std::string key;
    int64_t value = 0;
    int source_subtask = 0;
};

struct RouteTrace {
    std::string key;
    int source_subtask = 0;
    int key_group = -1;
    int target_subtask = 0;
    int from_chain_id = 0;
    int to_chain_id = 0;
    PartitionStrategy strategy = PartitionStrategy::Forward;
};

struct ExecutionTrace {
    std::size_t in_chain_calls = 0;
    std::size_t network_hops = 0;
    std::vector<RouteTrace> routes;
};
