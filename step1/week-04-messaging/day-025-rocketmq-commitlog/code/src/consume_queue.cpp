#include "consume_queue.hpp"

#include <algorithm>

namespace archdesign {

std::uint64_t tags_code(const std::string& tags) {
    std::uint64_t hash = 1469598103934665603ULL;
    for (unsigned char c : tags) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    return hash;
}

CQEntry ConsumeQueue::append(const Message& message) {
    QueueKey key{message.topic, message.queue_id};
    auto& queue = queues_[key];
    CQEntry entry{message.commitlog_offset, message.size, tags_code(message.tags),
                  static_cast<std::int64_t>(queue.size())};
    queue.push_back(entry);
    return entry;
}

std::vector<CQEntry> ConsumeQueue::read(const QueueKey& key, std::int64_t start,
                                        std::size_t count) const {
    std::vector<CQEntry> out;
    auto it = queues_.find(key);
    if (it == queues_.end() || start < 0) return out;
    const auto& queue = it->second;
    for (std::size_t i = static_cast<std::size_t>(start); i < queue.size() && out.size() < count;
         ++i) {
        out.push_back(queue[i]);
    }
    return out;
}

std::size_t ConsumeQueue::size(const QueueKey& key) const {
    auto it = queues_.find(key);
    return it == queues_.end() ? 0 : it->second.size();
}

std::size_t ConsumeQueue::total_entries() const {
    std::size_t total = 0;
    for (const auto& [key, queue] : queues_) {
        (void)key;
        total += queue.size();
    }
    return total;
}

std::vector<QueueKey> ConsumeQueue::keys() const {
    std::vector<QueueKey> out;
    out.reserve(queues_.size());
    for (const auto& [key, queue] : queues_) {
        (void)queue;
        out.push_back(key);
    }
    return out;
}

void ConsumeQueue::clear() { queues_.clear(); }

}  // namespace archdesign
