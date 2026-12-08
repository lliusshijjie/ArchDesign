// common.hpp
//
// RocketMQ 风格的消息：CommitLog 物理 offset + topic/queue 逻辑位置。
// queue_offset 是 ConsumeQueue 里的下标，不是 CommitLog 的字节位置。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using i64 = std::int64_t;
using u64 = std::uint64_t;
using Offset = std::int64_t;

struct Message {
    Offset commitlog_offset = -1;
    u64 size = 0;
    std::string topic;
    int queue_id = 0;
    std::string key;
    std::string tags;
    std::string body;
    i64 store_time_ms = 0;
    bool prepared = false;    // 事务半消息：先写 CommitLog，不建 ConsumeQueue
    bool rolled_back = false;
    bool dispatched = false;
    bool delayed = false;    // 延迟消息：到点才 dispatch
    std::int64_t queue_offset = -1;
    i64 deliver_at_ms = 0;
};

inline u64 message_size(const Message& message) {
    // 近似：固定头 + topic/queue/key/tags/body。
    return 64 + message.topic.size() + message.key.size() + message.tags.size() +
           message.body.size();
}

}  // namespace archdesign
