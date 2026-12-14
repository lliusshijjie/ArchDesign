#include "broker.hpp"

#include <functional>
#include <stdexcept>

namespace archdesign {

Broker::Broker(int partition_count, PartitionConfig config)
    : partition_count_(partition_count <= 0 ? 1 : partition_count), config_(config) {}

int Broker::partition_for(const std::string& key) const {
    return static_cast<int>(std::hash<std::string>{}(key) %
                            static_cast<std::size_t>(partition_count_));
}

TopicState& Broker::topic(const std::string& name) {
    auto it = topics_.find(name);
    if (it == topics_.end()) throw std::runtime_error("unknown topic");
    return it->second;
}

const TopicState& Broker::topic(const std::string& name) const {
    auto it = topics_.find(name);
    if (it == topics_.end()) throw std::runtime_error("unknown topic");
    return it->second;
}

ProduceResult Broker::produce(const std::string& topic_name, const std::string& key,
                              const std::string& value, i64 now_ms) {
    auto [it, inserted] = topics_.try_emplace(topic_name);
    if (inserted) {
        it->second.partitions.reserve(static_cast<std::size_t>(partition_count_));
        for (int i = 0; i < partition_count_; ++i) {
            it->second.partitions.push_back(std::make_unique<PartitionLog>(config_));
        }
    }
    const int partition = partition_for(key);
    const Offset offset = it->second.partitions[static_cast<std::size_t>(partition)]->append(
        key, value, now_ms);
    return ProduceResult{partition, offset};
}

std::vector<Record> Broker::fetch(const std::string& topic_name, const std::string& group,
                                  int partition, std::size_t count) {
    auto& log = *topic(topic_name).partitions.at(static_cast<std::size_t>(partition));
    auto& c = cursor(topic_name, group, partition);
    if (c.read < log.earliest_offset()) throw OffsetOutOfRange();
    auto records = log.read(c.read, count);
    if (!records.empty()) c.read = records.back().offset + 1;
    return records;
}

bool Broker::ack(const std::string& topic_name, const std::string& group, int partition,
                 Offset offset) {
    auto& c = cursor(topic_name, group, partition);
    if (offset < c.committed || offset >= c.read) return false;
    if (offset + 1 > c.committed) {
        c.committed = offset + 1;
        return true;
    }
    return false;
}

std::vector<Record> Broker::redeliver(const std::string& topic_name, const std::string& group,
                                      int partition) const {
    const auto& c = cursor(topic_name, group, partition);
    const auto& log = *topic(topic_name).partitions.at(static_cast<std::size_t>(partition));
    if (c.committed < log.earliest_offset()) throw OffsetOutOfRange();
    if (c.read <= c.committed) return {};
    return log.read(c.committed, static_cast<std::size_t>(c.read - c.committed));
}

std::size_t Broker::pending(const std::string& topic_name, const std::string& group,
                            int partition) const {
    const auto& c = cursor(topic_name, group, partition);
    return c.read > c.committed ? static_cast<std::size_t>(c.read - c.committed) : 0;
}

Offset Broker::committed(const std::string& topic_name, const std::string& group,
                         int partition) const {
    return cursor(topic_name, group, partition).committed;
}

Offset Broker::earliest(const std::string& topic_name, int partition) const {
    return topic(topic_name).partitions.at(static_cast<std::size_t>(partition))->earliest_offset();
}

Offset Broker::next_offset(const std::string& topic_name, int partition) const {
    return topic(topic_name).partitions.at(static_cast<std::size_t>(partition))->next_offset();
}

std::size_t Broker::record_count(const std::string& topic_name, int partition) const {
    const auto& log = *topic(topic_name).partitions.at(static_cast<std::size_t>(partition));
    std::size_t count = 0;
    for (const auto& segment : log.segments()) count += segment->size();
    return count;
}

std::size_t Broker::partition_count() const { return static_cast<std::size_t>(partition_count_); }

void Broker::rebuild(const std::string& topic_name) {
    for (auto& partition : topic(topic_name).partitions) partition->rebuild_index();
}

const PartitionLog& Broker::log(const std::string& topic_name, int partition) const {
    return *topic(topic_name).partitions.at(static_cast<std::size_t>(partition));
}

GroupCursor& Broker::cursor(const std::string& topic_name, const std::string& group,
                            int partition) {
    return cursors_[GroupPartition{group, topic_name, partition}];
}

const GroupCursor& Broker::cursor(const std::string& topic_name, const std::string& group,
                                  int partition) const {
    auto it = cursors_.find(GroupPartition{group, topic_name, partition});
    if (it == cursors_.end()) {
        static const GroupCursor initial{};
        return initial;
    }
    return it->second;
}

}  // namespace archdesign
