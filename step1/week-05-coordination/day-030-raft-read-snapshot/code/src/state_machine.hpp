// state_machine.hpp
//
// 最小 KV 状态机（SET/DEL）以及 ClusterConfig 多数派判定实现。

#pragma once

#include <map>
#include <optional>
#include <string>

#include "common.hpp"

namespace archdesign {

class KvStateMachine {
public:
    void apply(const std::string& command);
    std::optional<std::string> get(const std::string& key) const;
    std::size_t size() const;

    const std::map<std::string, std::string>& export_state() const;
    void restore(const std::map<std::string, std::string>& state);

private:
    std::map<std::string, std::string> kv_;
};

}  // namespace archdesign
