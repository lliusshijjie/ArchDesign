#pragma once

#include "graph_types.hpp"

#include <unordered_map>
#include <vector>

class StreamGraph {
public:
    int addOperator(const std::string& name,
                    int parallelism,
                    bool chaining_enabled = true,
                    const std::string& slot_sharing_group = "default");

    void connect(int from_id, int to_id, PartitionStrategy strategy);

    std::vector<OperatorChain> compileChains() const;

    const OperatorNode& node(int id) const;
    const std::vector<StreamEdge>& edges() const;

    std::vector<StreamEdge> outgoingEdges(int from_id) const;
    std::vector<StreamEdge> incomingEdges(int to_id) const;

private:
    bool isChainable(const StreamEdge& edge) const;

    std::vector<OperatorNode> nodes_;
    std::vector<StreamEdge> edges_;
    std::unordered_map<int, std::size_t> index_by_id_;
};
