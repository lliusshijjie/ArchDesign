// consume_queue.hpp
//
// ConsumeQueue：按 (topic, queueId) 建的轻量索引。
// 每个条目固定 20 字节：commitlog offset(8) + size(4) + tag hash(8)。
// 消费时先查 CQ 拿到 commitlog offset，再回 CommitLog 读 body。

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

struct QueueKey {
    std::string topic;
    int queue_id = 0;

    bool operator<(const QueueKey& other) const {
        return topic < other.topic || (topic == other.topic && queue_id < other.queue_id);
    }
};

struct CQEntry {
    Offset commitlog_offset = -1;
    u64 size = 0;
    u64 tags_code = 0;
    std::int64_t queue_offset = -1;
};

std::uint64_t tags_code(const std::string& tags);

class ConsumeQueue {
public:
    CQEntry append(const Message& message);
    std::vector<CQEntry> read(const QueueKey& key, std::int64_t start,
                              std::size_t count) const;

    std::size_t size(const QueueKey& key) const;
    std::size_t total_entries() const;
    std::vector<QueueKey> keys() const;
    void clear();

private:
    std::map<QueueKey, std::vector<CQEntry>> queues_;
};

}  // namespace archdesign
