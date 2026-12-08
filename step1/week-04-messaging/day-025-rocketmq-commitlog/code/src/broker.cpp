#include "broker.hpp"

#include <utility>

namespace archdesign {

Offset Broker::put(const std::string& topic, int queue_id, std::string key, std::string tags,
                   std::string body, i64 now_ms) {
    Message message{};
    message.topic = topic;
    message.queue_id = queue_id;
    message.key = std::move(key);
    message.tags = std::move(tags);
    message.body = std::move(body);
    message.store_time_ms = now_ms;
    message.deliver_at_ms = now_ms;

    const Offset offset = commitlog_.append(std::move(message));
    (void)dispatch(commitlog_.at(offset), now_ms);
    return offset;
}

Offset Broker::put_prepared(const std::string& topic, int queue_id, std::string key,
                            std::string tags, std::string body, i64 now_ms) {
    Message message{};
    message.topic = topic;
    message.queue_id = queue_id;
    message.key = std::move(key);
    message.tags = std::move(tags);
    message.body = std::move(body);
    message.store_time_ms = now_ms;
    message.deliver_at_ms = now_ms;
    message.prepared = true;

    return commitlog_.append(std::move(message));
}

Offset Broker::put_delayed(const std::string& topic, int queue_id, std::string key,
                           std::string tags, std::string body, i64 now_ms, i64 deliver_at_ms) {
    Message message{};
    message.topic = topic;
    message.queue_id = queue_id;
    message.key = std::move(key);
    message.tags = std::move(tags);
    message.body = std::move(body);
    message.store_time_ms = now_ms;
    message.deliver_at_ms = deliver_at_ms;
    message.delayed = true;

    const Offset offset = commitlog_.append(std::move(message));
    if (deliver_at_ms <= now_ms) (void)dispatch(commitlog_.at(offset), now_ms);
    return offset;
}

bool Broker::commit(Offset commitlog_offset, i64 now_ms) {
    if (commitlog_offset < 0 ||
        static_cast<std::size_t>(commitlog_offset) >= commitlog_.size()) {
        return false;
    }
    Message& message = commitlog_.at(commitlog_offset);
    if (!message.prepared || message.rolled_back) return false;
    message.prepared = false;
    message.deliver_at_ms = now_ms;
    return dispatch(message, now_ms);
}

bool Broker::rollback(Offset commitlog_offset) {
    if (commitlog_offset < 0 ||
        static_cast<std::size_t>(commitlog_offset) >= commitlog_.size()) {
        return false;
    }
    Message& message = commitlog_.at(commitlog_offset);
    if (!message.prepared) return false;
    message.prepared = false;
    message.rolled_back = true;
    return true;
}

std::size_t Broker::advance(i64 now_ms) {
    std::size_t count = 0;
    for (Message& message : commitlog_.messages()) {
        if (!message.dispatched && !message.prepared && !message.rolled_back &&
            (!message.delayed || message.deliver_at_ms <= now_ms) && dispatch(message, now_ms)) {
            ++count;
        }
    }
    return count;
}

std::size_t Broker::dispatch_all() {
    std::size_t count = 0;
    for (Message& message : commitlog_.messages()) {
        if (!message.dispatched && !message.prepared && !message.rolled_back &&
            !message.delayed && dispatch(message, message.store_time_ms)) {
            ++count;
        }
    }
    return count;
}

std::vector<Message> Broker::pull(const std::string& topic, int queue_id,
                                  std::int64_t start_queue_offset, std::size_t count,
                                  const std::string& tag_filter) const {
    std::vector<Message> out;
    const auto entries = consumequeue_.read(QueueKey{topic, queue_id}, start_queue_offset, count);
    for (const CQEntry& entry : entries) {
        const auto message = commitlog_.read(entry.commitlog_offset);
        if (!message) continue;
        if (!tag_filter.empty() && message->tags != tag_filter) continue;
        out.push_back(*message);
    }
    return out;
}

std::vector<Message> Broker::query(const std::string& key) const {
    std::vector<Message> out;
    for (Offset offset : index_.lookup(key)) {
        const auto message = commitlog_.read(offset);
        if (message) out.push_back(*message);
    }
    return out;
}

void Broker::rebuild_consume_queue() {
    consumequeue_.clear();
    index_.clear();
    for (Message& message : commitlog_.messages()) {
        message.dispatched = false;
        message.queue_offset = -1;
    }
    (void)dispatch_all();
}

std::size_t Broker::commitlog_size() const { return commitlog_.size(); }

u64 Broker::commitlog_bytes() const { return commitlog_.bytes(); }

std::size_t Broker::consumequeue_size(const std::string& topic, int queue_id) const {
    return consumequeue_.size(QueueKey{topic, queue_id});
}

std::size_t Broker::consumequeue_total() const { return consumequeue_.total_entries(); }

std::size_t Broker::index_size() const { return index_.size(); }

const CommitLog& Broker::commitlog() const { return commitlog_; }

bool Broker::dispatch(Message& message, i64 now_ms) {
    if (message.dispatched || message.prepared || message.rolled_back) return false;
    if (message.delayed && message.deliver_at_ms > now_ms) return false;
    const CQEntry entry = consumequeue_.append(message);
    message.queue_offset = entry.queue_offset;
    message.dispatched = true;
    index_.add(message.key, message.commitlog_offset);
    return true;
}

}  // namespace archdesign
