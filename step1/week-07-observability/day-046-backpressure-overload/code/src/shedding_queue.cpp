#include "shedding_queue.hpp"

#include <algorithm>
#include <cmath>

namespace archdesign {

SheddingQueue::SheddingQueue(std::size_t capacity, DropPolicy policy)
    : capacity_(std::max<std::size_t>(1, capacity)), policy_(policy) {}

bool SheddingQueue::enqueue(QueueItem item) {
    if (queue_.size() < capacity_) {
        queue_.push_back(item);
        return true;
    }

    if (policy_ == DropPolicy::DropTail) {
        ++dropped_overflow_;
        return false;
    }

    if (policy_ == DropPolicy::DropHead) {
        queue_.pop_front();
        queue_.push_back(item);
        ++dropped_overflow_;
        return true;
    }

    // PriorityShed: 仅当新请求优先级严格高于队列中最低优先级项时淘汰后者。
    auto lowest = queue_.begin();
    for (auto it = queue_.begin(); it != queue_.end(); ++it) {
        if (it->priority < lowest->priority) lowest = it;
    }
    if (item.priority > lowest->priority) {
        queue_.erase(lowest);
        queue_.push_back(item);
        ++dropped_overflow_;
        return true;
    }

    ++dropped_overflow_;
    return false;
}

std::optional<QueueItem> SheddingQueue::dequeue(Ms now_ms) {
    while (!queue_.empty()) {
        QueueItem item = queue_.front();
        queue_.pop_front();
        if (item.deadline_ms > 0 && now_ms >= item.deadline_ms) {
            ++dropped_expired_;
            continue;
        }
        return item;
    }
    return std::nullopt;
}

std::size_t SheddingQueue::size() const { return queue_.size(); }
std::uint64_t SheddingQueue::dropped_overflow() const { return dropped_overflow_; }
std::uint64_t SheddingQueue::dropped_expired() const { return dropped_expired_; }

CoDelQueue::CoDelQueue(CoDelConfig config) : config_(config) {}

void CoDelQueue::enqueue(QueueItem item) { queue_.push_back(item); }

std::optional<QueueItem> CoDelQueue::dequeue(Ms now_ms) {
    while (!queue_.empty()) {
        QueueItem item = queue_.front();
        queue_.pop_front();
        const Ms sojourn = now_ms - item.enqueued_ms;

        if (sojourn < config_.target_delay_ms) {
            first_above_time_ms_ = -1;
            dropping_ = false;
            return item;
        }

        if (first_above_time_ms_ < 0) {
            first_above_time_ms_ = now_ms + config_.interval_ms;
            return item;
        }

        if (!dropping_) {
            if (now_ms >= first_above_time_ms_) {
                dropping_ = true;
                drop_seq_ = 1;
                drop_next_ms_ = now_ms + config_.interval_ms;
                ++dropped_count_;
                continue;  // 丢弃当前 standing queue 队头
            }
            return item;
        }

        if (now_ms >= drop_next_ms_) {
            ++drop_seq_;
            const double step = static_cast<double>(config_.interval_ms) /
                                std::sqrt(static_cast<double>(drop_seq_));
            drop_next_ms_ = now_ms + std::max<Ms>(1, static_cast<Ms>(step));
            ++dropped_count_;
            continue;
        }
        return item;
    }
    first_above_time_ms_ = -1;
    return std::nullopt;
}

bool CoDelQueue::is_dropping() const { return dropping_; }
std::uint64_t CoDelQueue::dropped_count() const { return dropped_count_; }
std::size_t CoDelQueue::size() const { return queue_.size(); }

}  // namespace archdesign
