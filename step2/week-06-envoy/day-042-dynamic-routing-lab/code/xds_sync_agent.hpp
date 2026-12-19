#pragma once

#include "lab_types.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

// 控制面同步代理：合并 xDS 版本/nonce 校验、ACK/NACK 回执与缺失 EDS 时的 Warming 门控。
class XdsSyncAgent {
public:
    LabAck onXdsBundle(const LabXdsBundle& bundle,
                       const std::set<std::string>& ready_eds_names);

    // 当新的 EDS 到达后尝试激活正在 warming 的配置包；若成功激活返回 true。
    bool tryPromoteWarming(const std::set<std::string>& ready_eds_names,
                           LabXdsBundle& out_promoted);

    const std::string& activeVersion() const { return active_version_; }
    bool hasWarming() const { return has_warming_; }
    uint64_t ackCount() const { return ack_count_; }
    uint64_t nackCount() const { return nack_count_; }

private:
    bool validateBundle(const LabXdsBundle& bundle, std::string& err) const;

    uint64_t last_seen_seq_ = 0;
    std::string active_version_;
    bool has_warming_ = false;
    LabXdsBundle warming_bundle_;
    uint64_t ack_count_ = 0;
    uint64_t nack_count_ = 0;
};
