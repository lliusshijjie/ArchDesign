// data_tree.hpp
//
// 层次化 ZNode 数据树：持久化/临时/顺序节点、CAS 版本、一次性 Watch 与快照。

#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

struct ZNode {
    std::string data;
    Stat stat;
    std::set<std::string> children;
    std::uint32_t seq_counter = 0;
};

struct DataTreeSnapshot {
    std::map<std::string, ZNode> nodes;
    std::map<SessionId, std::set<std::string>> ephemerals;
};

class DataTree {
public:
    DataTree();

    // 在 ZAB 广播提交后按严格 zxid 顺序应用事务。
    ZkResult apply_txn(Zxid zxid, const Txn& txn);

    // 读接口：watch_id != 0 时注册一次性 watch。
    ZkResult get_data(const std::string& path, WatcherId watch_id = 0);
    ZkResult exists(const std::string& path, WatcherId watch_id = 0);
    std::pair<ZkError, std::vector<std::string>> get_children(const std::string& path,
                                                              WatcherId watch_id = 0);

    std::vector<WatchEvent> poll_events(WatcherId watcher_id);

    DataTreeSnapshot snapshot() const;
    void restore(const DataTreeSnapshot& snap);

    std::size_t node_count() const;

private:
    static bool is_valid_path(const std::string& path);
    static std::string parent_path(const std::string& path);
    static std::string format_seq(std::uint32_t seq);

    void fire_data_watches(const std::string& path, WatchEventType type, Zxid zxid);
    void fire_child_watches(const std::string& parent, Zxid zxid);

    ZkResult apply_create(Zxid zxid, const Txn& txn);
    ZkResult apply_set_data(Zxid zxid, const Txn& txn);
    ZkResult apply_delete(Zxid zxid, const Txn& txn);
    ZkResult apply_close_session(Zxid zxid, SessionId session_id);

    std::map<std::string, ZNode> nodes_;
    std::map<SessionId, std::set<std::string>> ephemerals_;
    std::map<std::string, std::set<WatcherId>> data_watches_;
    std::map<std::string, std::set<WatcherId>> child_watches_;
    std::map<WatcherId, std::vector<WatchEvent>> event_inbox_;
};

}  // namespace archdesign
