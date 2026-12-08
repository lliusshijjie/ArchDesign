// broker.hpp
//
// 把 CommitLog、ConsumeQueue、IndexFile 串起来：
//   put -> CommitLog.append -> 异步/同步 dispatch -> ConsumeQueue + IndexFile
//   pull -> ConsumeQueue 找到 commitlog offset -> 回 CommitLog 读 body
//
// 事务半消息只写 CommitLog，commit 后才 dispatch；延迟消息到点才 dispatch。

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "commit_log.hpp"
#include "common.hpp"
#include "consume_queue.hpp"
#include "index_file.hpp"

namespace archdesign {

class Broker {
public:
    Offset put(const std::string& topic, int queue_id, std::string key, std::string tags,
               std::string body, i64 now_ms);
    Offset put_prepared(const std::string& topic, int queue_id, std::string key,
                        std::string tags, std::string body, i64 now_ms);
    Offset put_delayed(const std::string& topic, int queue_id, std::string key,
                       std::string tags, std::string body, i64 now_ms, i64 deliver_at_ms);

    bool commit(Offset commitlog_offset, i64 now_ms);
    bool rollback(Offset commitlog_offset);
    std::size_t advance(i64 now_ms);
    std::size_t dispatch_all();

    std::vector<Message> pull(const std::string& topic, int queue_id,
                              std::int64_t start_queue_offset, std::size_t count,
                              const std::string& tag_filter = "") const;
    std::vector<Message> query(const std::string& key) const;

    // 崩溃恢复：清空派生索引，从 CommitLog 重建 CQ/Index。
    void rebuild_consume_queue();

    std::size_t commitlog_size() const;
    u64 commitlog_bytes() const;
    std::size_t consumequeue_size(const std::string& topic, int queue_id) const;
    std::size_t consumequeue_total() const;
    std::size_t index_size() const;
    const CommitLog& commitlog() const;

private:
    bool dispatch(Message& message, i64 now_ms);

    CommitLog commitlog_;
    ConsumeQueue consumequeue_;
    IndexFile index_;
};

}  // namespace archdesign
