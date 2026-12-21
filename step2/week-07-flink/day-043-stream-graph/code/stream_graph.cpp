#include "stream_graph.hpp"

#include <stdexcept>
#include <unordered_set>

int StreamGraph::addOperator(const std::string& name,
                             int parallelism,
                             bool chaining_enabled,
                             const std::string& slot_sharing_group)
{
    if (parallelism <= 0) {
        throw std::invalid_argument("parallelism must be positive");
    }
    const int id = static_cast<int>(nodes_.size()) + 1;
    OperatorNode op;
    op.id = id;
    op.name = name;
    op.parallelism = parallelism;
    op.chaining_enabled = chaining_enabled;
    op.slot_sharing_group = slot_sharing_group;
    index_by_id_[id] = nodes_.size();
    nodes_.push_back(std::move(op));
    return id;
}

void StreamGraph::connect(int from_id, int to_id, PartitionStrategy strategy)
{
    (void)node(from_id);
    (void)node(to_id);
    edges_.push_back(StreamEdge{from_id, to_id, strategy});
}

const OperatorNode& StreamGraph::node(int id) const
{
    const auto it = index_by_id_.find(id);
    if (it == index_by_id_.end()) {
        throw std::out_of_range("unknown operator id: " + std::to_string(id));
    }
    return nodes_[it->second];
}

const std::vector<StreamEdge>& StreamGraph::edges() const
{
    return edges_;
}

std::vector<StreamEdge> StreamGraph::outgoingEdges(int from_id) const
{
    std::vector<StreamEdge> out;
    for (const auto& edge : edges_) {
        if (edge.from_id == from_id) {
            out.push_back(edge);
        }
    }
    return out;
}

std::vector<StreamEdge> StreamGraph::incomingEdges(int to_id) const
{
    std::vector<StreamEdge> in;
    for (const auto& edge : edges_) {
        if (edge.to_id == to_id) {
            in.push_back(edge);
        }
    }
    return in;
}

bool StreamGraph::isChainable(const StreamEdge& edge) const
{
    const OperatorNode& up = node(edge.from_id);
    const OperatorNode& down = node(edge.to_id);
    if (edge.strategy != PartitionStrategy::Forward) {
        return false;
    }
    if (!up.chaining_enabled || !down.chaining_enabled) {
        return false;
    }
    if (up.parallelism != down.parallelism) {
        return false;
    }
    if (up.slot_sharing_group != down.slot_sharing_group) {
        return false;
    }
    // Single downstream input required for operator chaining.
    if (incomingEdges(down.id).size() != 1) {
        return false;
    }
    // Upstream must have a single outgoing edge to fuse straight through.
    if (outgoingEdges(up.id).size() != 1) {
        return false;
    }
    return true;
}

std::vector<OperatorChain> StreamGraph::compileChains() const
{
    std::unordered_set<int> visited;
    std::vector<OperatorChain> chains;

    for (const auto& op : nodes_) {
        if (visited.count(op.id) != 0) {
            continue;
        }
        // Only start a chain from a node that is not chainable from its predecessor.
        bool chained_from_parent = false;
        const auto in_edges = incomingEdges(op.id);
        if (in_edges.size() == 1 && isChainable(in_edges[0])) {
            chained_from_parent = true;
        }
        if (chained_from_parent) {
            continue;
        }

        OperatorChain chain;
        chain.chain_id = static_cast<int>(chains.size()) + 1;
        chain.parallelism = op.parallelism;
        chain.slot_sharing_group = op.slot_sharing_group;

        int current_id = op.id;
        while (true) {
            visited.insert(current_id);
            chain.operator_ids.push_back(current_id);
            const auto out_edges = outgoingEdges(current_id);
            if (out_edges.size() == 1 && isChainable(out_edges[0])) {
                current_id = out_edges[0].to_id;
            } else {
                break;
            }
        }
        chains.push_back(std::move(chain));
    }

    return chains;
}
