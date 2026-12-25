// common.hpp
//
// ZooKeeper/ZAB 的最小类型：Zxid、Session、ZNode Stat、Watch 与事务。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using NodeId = int;
using SessionId = std::uint64_t;
using WatcherId = std::uint64_t;
using Ms = std::int64_t;
using Zxid = std::uint64_t;

inline Zxid make_zxid(std::uint32_t epoch, std::uint32_t counter) {
    return (static_cast<Zxid>(epoch) << 32) | static_cast<Zxid>(counter);
}

inline std::uint32_t zxid_epoch(Zxid zxid) { return static_cast<std::uint32_t>(zxid >> 32); }

inline std::uint32_t zxid_counter(Zxid zxid) {
    return static_cast<std::uint32_t>(zxid & 0xffffffffu);
}

enum class CreateMode {
    Persistent,
    Ephemeral,
    PersistentSequential,
    EphemeralSequential
};

struct Stat {
    Zxid czxid = 0;
    Zxid mzxid = 0;
    std::int32_t version = 0;
    std::int32_t cversion = 0;
    SessionId ephemeral_owner = 0;
};

enum class WatchEventType {
    NodeCreated,
    NodeDataChanged,
    NodeDeleted,
    NodeChildrenChanged
};

struct WatchEvent {
    WatchEventType type = WatchEventType::NodeDataChanged;
    std::string path;
    Zxid zxid = 0;
    WatcherId watcher_id = 0;
};

enum class TxnType {
    Create,
    SetData,
    Delete,
    CloseSession
};

struct Txn {
    TxnType type = TxnType::Create;
    std::string path;
    std::string data;
    CreateMode mode = CreateMode::Persistent;
    std::int32_t expected_version = -1;  // -1 表示不做 CAS 版本校验
    SessionId session_id = 0;
};

struct Proposal {
    Zxid zxid = 0;
    Txn txn;
};

enum class ZkError {
    Ok,
    NoNode,
    NodeExists,
    BadVersion,
    NotEmpty,
    NoChildrenForEphemerals,
    SessionExpired,
    NoLeader,
    InvalidPath
};

struct ZkResult {
    ZkError error = ZkError::Ok;
    std::string path;
    std::string data;
    Stat stat;
    Zxid zxid = 0;
};

enum class ZabRole {
    Looking,
    Following,
    Leading
};

}  // namespace archdesign
