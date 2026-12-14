// broker.hpp
//
// Mini Broker：topic -> partitions -> PartitionLog；consumer group 的
// read/committed 两个 offset 模拟“至少一次 + ack”。
//
// fetch 从 read 读并推进 read；ack 才推进 committed；
// 未 ack 的范围 [committed, read) 可以 redeliver。

#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "partition_log.hpp"

namespace archdesign {

class OffsetOutOfRange : public std::runtime_error {
public:
    OffsetOutOfRange() : std::runtime_error("offset out of range") {}
};

struct GroupCursor {
    Offset read = 0;
    Offset committed = 0;
};

struct GroupPartition {
    std::string group;
    std::string topic;
    int partition = 0;

    bool operator<(const GroupPartition& other) const {
        if (group != other.group) return group < other.group;
        if (topic != other.topic) return topic < other.topic;
        return partition < other.partition;
    }
};

struct TopicState {
    std::vector<std::unique_ptr<PartitionLog>> partitions;
};

class Broker {
public:
    explicit Broker(int partition_count = 4, PartitionConfig config = {});

    ProduceResult produce(const std::string& topic, const std::string& key,
                          const std::string& value, i64 now_ms);

    std::vector<Record> fetch(const std::string& topic, const std::string& group,
                              int partition, std::size_t count);
    bool ack(const std::string& topic, const std::string& group, int partition, Offset offset);
    std::vector<Record> redeliver(const std::string& topic, const std::string& group,
                                  int partition) const;

    std::size_t pending(const std::string& topic, const std::string& group,
                        int partition) const;
    Offset committed(const std::string& topic, const std::string& group, int partition) const;
    Offset earliest(const std::string& topic, int partition) const;
    Offset next_offset(const std::string& topic, int partition) const;
    std::size_t record_count(const std::string& topic, int partition) const;
    std::size_t partition_count() const;
    void rebuild(const std::string& topic);
    const PartitionLog& log(const std::string& topic, int partition) const;

private:
    TopicState& topic(const std::string& name);
    const TopicState& topic(const std::string& name) const;
    GroupCursor& cursor(const std::string& topic, const std::string& group, int partition);
    const GroupCursor& cursor(const std::string& topic, const std::string& group,
                              int partition) const;
    int partition_for(const std::string& key) const;

    int partition_count_;
    PartitionConfig config_;
    std::map<std::string, TopicState> topics_;
    std::map<GroupPartition, GroupCursor> cursors_;
};

}  // namespace archdesign
