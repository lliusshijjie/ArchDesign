#include "data_tree.hpp"

#include <iomanip>
#include <sstream>

namespace archdesign {

DataTree::DataTree() {
    ZNode root;
    root.stat.czxid = 0;
    root.stat.mzxid = 0;
    nodes_["/"] = std::move(root);
}

bool DataTree::is_valid_path(const std::string& path) {
    if (path.empty() || path.front() != '/') return false;
    if (path.size() > 1 && path.back() == '/') return false;
    if (path.find("//") != std::string::npos) return false;
    return true;
}

std::string DataTree::parent_path(const std::string& path) {
    const std::size_t pos = path.rfind('/');
    if (pos == std::string::npos || pos == 0) return "/";
    return path.substr(0, pos);
}

std::string DataTree::format_seq(std::uint32_t seq) {
    std::ostringstream oss;
    oss << std::setw(10) << std::setfill('0') << seq;
    return oss.str();
}

void DataTree::fire_data_watches(const std::string& path, WatchEventType type, Zxid zxid) {
    auto it = data_watches_.find(path);
    if (it == data_watches_.end()) return;
    for (WatcherId wid : it->second) {
        event_inbox_[wid].push_back(WatchEvent{type, path, zxid, wid});
    }
    data_watches_.erase(it);  // one-shot: 触发后立即摘除
}

void DataTree::fire_child_watches(const std::string& parent, Zxid zxid) {
    auto it = child_watches_.find(parent);
    if (it == child_watches_.end()) return;
    for (WatcherId wid : it->second) {
        event_inbox_[wid].push_back(WatchEvent{WatchEventType::NodeChildrenChanged, parent, zxid, wid});
    }
    child_watches_.erase(it);  // one-shot: 触发后立即摘除
}

ZkResult DataTree::apply_txn(Zxid zxid, const Txn& txn) {
    switch (txn.type) {
        case TxnType::Create:
            return apply_create(zxid, txn);
        case TxnType::SetData:
            return apply_set_data(zxid, txn);
        case TxnType::Delete:
            return apply_delete(zxid, txn);
        case TxnType::CloseSession:
            return apply_close_session(zxid, txn.session_id);
    }
    return ZkResult{ZkError::InvalidPath, txn.path, "", {}, zxid};
}

ZkResult DataTree::apply_create(Zxid zxid, const Txn& txn) {
    if (!is_valid_path(txn.path) || txn.path == "/") {
        return ZkResult{ZkError::InvalidPath, txn.path, "", {}, zxid};
    }

    const std::string parent = parent_path(txn.path);
    auto pit = nodes_.find(parent);
    if (pit == nodes_.end()) return ZkResult{ZkError::NoNode, txn.path, "", {}, zxid};
    if (pit->second.stat.ephemeral_owner != 0) {
        return ZkResult{ZkError::NoChildrenForEphemerals, txn.path, "", {}, zxid};
    }

    const bool sequential = (txn.mode == CreateMode::PersistentSequential ||
                             txn.mode == CreateMode::EphemeralSequential);
    const bool ephemeral =
        (txn.mode == CreateMode::Ephemeral || txn.mode == CreateMode::EphemeralSequential);

    std::string final_path = txn.path;
    if (sequential) {
        final_path += format_seq(pit->second.seq_counter++);
    }
    if (nodes_.count(final_path) != 0) {
        return ZkResult{ZkError::NodeExists, final_path, "", {}, zxid};
    }

    ZNode node;
    node.data = txn.data;
    node.stat.czxid = zxid;
    node.stat.mzxid = zxid;
    node.stat.version = 0;
    node.stat.cversion = 0;
    node.stat.ephemeral_owner = ephemeral ? txn.session_id : 0;

    const std::string child_name = final_path.substr(parent == "/" ? 1 : parent.size() + 1);
    pit->second.children.insert(child_name);
    ++pit->second.stat.cversion;

    nodes_[final_path] = node;
    if (ephemeral && txn.session_id != 0) {
        ephemerals_[txn.session_id].insert(final_path);
    }

    fire_data_watches(final_path, WatchEventType::NodeCreated, zxid);
    fire_child_watches(parent, zxid);
    return ZkResult{ZkError::Ok, final_path, node.data, node.stat, zxid};
}

ZkResult DataTree::apply_set_data(Zxid zxid, const Txn& txn) {
    if (!is_valid_path(txn.path)) return ZkResult{ZkError::InvalidPath, txn.path, "", {}, zxid};
    auto it = nodes_.find(txn.path);
    if (it == nodes_.end()) return ZkResult{ZkError::NoNode, txn.path, "", {}, zxid};
    if (txn.expected_version >= 0 && it->second.stat.version != txn.expected_version) {
        return ZkResult{ZkError::BadVersion, txn.path, "", it->second.stat, zxid};
    }

    it->second.data = txn.data;
    it->second.stat.mzxid = zxid;
    ++it->second.stat.version;
    fire_data_watches(txn.path, WatchEventType::NodeDataChanged, zxid);
    return ZkResult{ZkError::Ok, txn.path, it->second.data, it->second.stat, zxid};
}

ZkResult DataTree::apply_delete(Zxid zxid, const Txn& txn) {
    if (!is_valid_path(txn.path) || txn.path == "/") {
        return ZkResult{ZkError::InvalidPath, txn.path, "", {}, zxid};
    }
    auto it = nodes_.find(txn.path);
    if (it == nodes_.end()) return ZkResult{ZkError::NoNode, txn.path, "", {}, zxid};
    if (txn.expected_version >= 0 && it->second.stat.version != txn.expected_version) {
        return ZkResult{ZkError::BadVersion, txn.path, "", it->second.stat, zxid};
    }
    if (!it->second.children.empty()) {
        return ZkResult{ZkError::NotEmpty, txn.path, "", it->second.stat, zxid};
    }

    const SessionId owner = it->second.stat.ephemeral_owner;
    if (owner != 0) {
        auto eit = ephemerals_.find(owner);
        if (eit != ephemerals_.end()) {
            eit->second.erase(txn.path);
            if (eit->second.empty()) ephemerals_.erase(eit);
        }
    }

    const std::string parent = parent_path(txn.path);
    auto pit = nodes_.find(parent);
    if (pit != nodes_.end()) {
        const std::string child_name = txn.path.substr(parent == "/" ? 1 : parent.size() + 1);
        pit->second.children.erase(child_name);
        ++pit->second.stat.cversion;
    }

    nodes_.erase(it);
    fire_data_watches(txn.path, WatchEventType::NodeDeleted, zxid);
    fire_child_watches(parent, zxid);
    return ZkResult{ZkError::Ok, txn.path, "", {}, zxid};
}

ZkResult DataTree::apply_close_session(Zxid zxid, SessionId session_id) {
    auto it = ephemerals_.find(session_id);
    if (it == ephemerals_.end()) return ZkResult{ZkError::Ok, "", "", {}, zxid};

    // 先拷贝列表，避免迭代时修改 map。
    const std::vector<std::string> paths(it->second.begin(), it->second.end());
    for (const std::string& p : paths) {
        Txn del;
        del.type = TxnType::Delete;
        del.path = p;
        del.expected_version = -1;
        (void)apply_delete(zxid, del);
    }
    return ZkResult{ZkError::Ok, "", "", {}, zxid};
}

ZkResult DataTree::get_data(const std::string& path, WatcherId watch_id) {
    if (!is_valid_path(path)) return ZkResult{ZkError::InvalidPath, path, "", {}, 0};
    auto it = nodes_.find(path);
    if (it == nodes_.end()) return ZkResult{ZkError::NoNode, path, "", {}, 0};
    if (watch_id != 0) data_watches_[path].insert(watch_id);
    return ZkResult{ZkError::Ok, path, it->second.data, it->second.stat, it->second.stat.mzxid};
}

ZkResult DataTree::exists(const std::string& path, WatcherId watch_id) {
    if (!is_valid_path(path)) return ZkResult{ZkError::InvalidPath, path, "", {}, 0};
    if (watch_id != 0) data_watches_[path].insert(watch_id);
    auto it = nodes_.find(path);
    if (it == nodes_.end()) return ZkResult{ZkError::NoNode, path, "", {}, 0};
    return ZkResult{ZkError::Ok, path, "", it->second.stat, it->second.stat.mzxid};
}

std::pair<ZkError, std::vector<std::string>> DataTree::get_children(const std::string& path,
                                                                    WatcherId watch_id) {
    if (!is_valid_path(path)) return {ZkError::InvalidPath, {}};
    auto it = nodes_.find(path);
    if (it == nodes_.end()) return {ZkError::NoNode, {}};
    if (watch_id != 0) child_watches_[path].insert(watch_id);
    return {ZkError::Ok, std::vector<std::string>(it->second.children.begin(),
                                                  it->second.children.end())};
}

std::vector<WatchEvent> DataTree::poll_events(WatcherId watcher_id) {
    auto it = event_inbox_.find(watcher_id);
    if (it == event_inbox_.end()) return {};
    std::vector<WatchEvent> events = std::move(it->second);
    event_inbox_.erase(it);
    return events;
}

DataTreeSnapshot DataTree::snapshot() const { return DataTreeSnapshot{nodes_, ephemerals_}; }

void DataTree::restore(const DataTreeSnapshot& snap) {
    nodes_ = snap.nodes;
    ephemerals_ = snap.ephemerals;
}

std::size_t DataTree::node_count() const { return nodes_.size(); }

}  // namespace archdesign
