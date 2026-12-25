#include "state_machine.hpp"

#include <sstream>

namespace archdesign {

namespace {

bool subset_has_quorum(const std::set<NodeId>& group, const std::set<NodeId>& acks) {
    if (group.empty()) return false;
    std::size_t count = 0;
    for (NodeId id : group) {
        if (acks.count(id) != 0) ++count;
    }
    return count >= (group.size() / 2 + 1);
}

}  // namespace

bool ClusterConfig::is_joint() const { return !new_voters.empty(); }

bool ClusterConfig::is_voter(NodeId id) const {
    return voters.count(id) != 0 || new_voters.count(id) != 0;
}

bool ClusterConfig::is_learner(NodeId id) const {
    return learners.count(id) != 0 && !is_voter(id);
}

bool ClusterConfig::has_quorum(const std::set<NodeId>& acks) const {
    if (!subset_has_quorum(voters, acks)) return false;
    if (is_joint() && !subset_has_quorum(new_voters, acks)) return false;
    return true;
}

std::set<NodeId> ClusterConfig::all_members() const {
    std::set<NodeId> members = voters;
    members.insert(new_voters.begin(), new_voters.end());
    members.insert(learners.begin(), learners.end());
    return members;
}

std::set<NodeId> ClusterConfig::all_voters() const {
    std::set<NodeId> all = voters;
    all.insert(new_voters.begin(), new_voters.end());
    return all;
}

void KvStateMachine::apply(const std::string& command) {
    std::istringstream iss(command);
    std::string op;
    iss >> op;
    if (op == "SET") {
        std::string key;
        std::string value;
        if (iss >> key) {
            std::getline(iss, value);
            if (!value.empty() && value.front() == ' ') value.erase(value.begin());
            kv_[key] = value;
        }
    } else if (op == "DEL") {
        std::string key;
        if (iss >> key) kv_.erase(key);
    }
}

std::optional<std::string> KvStateMachine::get(const std::string& key) const {
    auto it = kv_.find(key);
    if (it == kv_.end()) return std::nullopt;
    return it->second;
}

std::size_t KvStateMachine::size() const { return kv_.size(); }

const std::map<std::string, std::string>& KvStateMachine::export_state() const { return kv_; }

void KvStateMachine::restore(const std::map<std::string, std::string>& state) { kv_ = state; }

}  // namespace archdesign
