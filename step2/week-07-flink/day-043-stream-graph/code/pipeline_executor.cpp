#include "pipeline_executor.hpp"

#include <stdexcept>

PipelineExecutor::PipelineExecutor(const StreamGraph& graph, const KeyGroupPartitioner& partitioner)
    : graph_(graph), partitioner_(partitioner), chains_(graph.compileChains())
{
    for (const auto& chain : chains_) {
        for (int op_id : chain.operator_ids) {
            operator_to_chain_[op_id] = chain.chain_id;
        }
    }
}

const std::vector<OperatorChain>& PipelineExecutor::chains() const
{
    return chains_;
}

ExecutionTrace PipelineExecutor::execute(const std::vector<StreamRecord>& records)
{
    ExecutionTrace trace;
    if (chains_.empty()) {
        return trace;
    }

    for (const auto& rec : records) {
        int current_chain_idx = 0;
        int current_subtask = rec.source_subtask % chains_[0].parallelism;

        while (true) {
            const OperatorChain& chain = chains_[static_cast<std::size_t>(current_chain_idx)];
            if (chain.operator_ids.size() > 1) {
                trace.in_chain_calls += (chain.operator_ids.size() - 1);
            }

            const int tail_op_id = chain.operator_ids.back();
            const auto out_edges = graph_.outgoingEdges(tail_op_id);
            if (out_edges.empty()) {
                break;
            }
            const StreamEdge& edge = out_edges[0];
            const int next_chain_id = operator_to_chain_.at(edge.to_id);
            int next_chain_idx = -1;
            for (std::size_t i = 0; i < chains_.size(); ++i) {
                if (chains_[i].chain_id == next_chain_id) {
                    next_chain_idx = static_cast<int>(i);
                    break;
                }
            }
            if (next_chain_idx < 0) {
                throw std::runtime_error("missing downstream chain");
            }

            const OperatorChain& next_chain = chains_[static_cast<std::size_t>(next_chain_idx)];
            RouteTrace rt;
            rt.key = rec.key;
            rt.source_subtask = current_subtask;
            rt.from_chain_id = chain.chain_id;
            rt.to_chain_id = next_chain.chain_id;
            rt.strategy = edge.strategy;

            if (edge.strategy == PartitionStrategy::Forward) {
                rt.target_subtask = current_subtask % next_chain.parallelism;
            } else if (edge.strategy == PartitionStrategy::HashKeyBy) {
                rt.key_group = partitioner_.keyGroupForKey(rec.key);
                rt.target_subtask = partitioner_.subtaskForKeyGroup(rt.key_group, next_chain.parallelism);
            } else {
                const std::size_t cursor = rebalance_cursor_[edge.from_id]++;
                rt.target_subtask = static_cast<int>(cursor % static_cast<std::size_t>(next_chain.parallelism));
            }

            trace.network_hops += 1;
            trace.routes.push_back(rt);
            current_chain_idx = next_chain_idx;
            current_subtask = rt.target_subtask;
        }
    }

    return trace;
}
