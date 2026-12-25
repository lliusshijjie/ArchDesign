// timer_service.hpp
//
// Day 55 可控时钟定时器服务（一次性/周期性/取消）。

#pragma once

#include <functional>
#include <mutex>
#include <queue>
#include <set>
#include <vector>

#include "common.hpp"

namespace archdesign {

class TimerService {
public:
    TimerId schedule_after(Ms delay_ms, std::function<void()> cb);
    TimerId schedule_every(Ms period_ms, std::function<void()> cb);
    bool cancel(TimerId id);

    std::size_t advance_to(Ms target_ms);
    Ms now_ms() const;
    std::size_t pending_count() const;

private:
    struct Entry {
        Ms fire_ms = 0;
        TimerId id = 0;
        Ms period_ms = 0;  // 0 表示一次性
        std::function<void()> cb;

        bool operator>(const Entry& other) const {
            if (fire_ms != other.fire_ms) return fire_ms > other.fire_ms;
            return id > other.id;
        }
    };

    mutable std::mutex mu_;
    Ms now_ms_ = 0;
    TimerId next_id_ = 1;
    std::set<TimerId> cancelled_;
    std::set<TimerId> active_ids_;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> heap_;
};

}  // namespace archdesign
