// shedding_queue.hpp
//
// 有界负载均衡/丢弃队列（DropTail/DropHead/PriorityShed + deadline 淘汰）与 CoDel 队列。

#pragma once

#include <cstdint>
#include <deque>
#include <optional>

#include "common.hpp"

namespace archdesign {

class SheddingQueue {
public:
    SheddingQueue(std::size_t capacity, DropPolicy policy = DropPolicy::DropTail);

    bool enqueue(QueueItem item);
    std::optional<QueueItem> dequeue(Ms now_ms);

    std::size_t size() const;
    std::uint64_t dropped_overflow() const;
    std::uint64_t dropped_expired() const;

private:
    std::size_t capacity_;
    DropPolicy policy_;
    std::deque<QueueItem> queue_;
    std::uint64_t dropped_overflow_ = 0;
    std::uint64_t dropped_expired_ = 0;
};

class CoDelQueue {
public:
    explicit CoDelQueue(CoDelConfig config = {});

    void enqueue(QueueItem item);
    std::optional<QueueItem> dequeue(Ms now_ms);

    bool is_dropping() const;
    std::uint64_t dropped_count() const;
    std::size_t size() const;

private:
    CoDelConfig config_;
    std::deque<QueueItem> queue_;
    Ms first_above_time_ms_ = -1;
    Ms drop_next_ms_ = 0;
    std::uint64_t drop_seq_ = 0;
    bool dropping_ = false;
    std::uint64_t dropped_count_ = 0;
};

}  // namespace archdesign
