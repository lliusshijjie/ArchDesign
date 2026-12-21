#pragma once

#include "graph_types.hpp"
#include "key_group_partitioner.hpp"
#include "stream_graph.hpp"

#include <unordered_map>
#include <vector>

class PipelineExecutor {
public:
    PipelineExecutor(const StreamGraph& graph, const KeyGroupPartitioner& partitioner);

    ExecutionTrace execute(const std::vector<StreamRecord>& records);
    const std::vector<OperatorChain>& chains() const;

private:
    const StreamGraph& graph_;
    const KeyGroupPartitioner& partitioner_;
    std::vector<OperatorChain> chains_;
    std::unordered_map<int, int> operator_to_chain_;
    std::unordered_map<int, std::size_t> rebalance_cursor_;
};
