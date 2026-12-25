// timer_service.cpp
//
// Day 55 定时器服务实现。

#include "timer_service.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

TimerId TimerService::schedule_after(Ms delay_ms, std::function<void()> cb) {
    std::lock_guard<std::mutex> lock(mu_);
    const TimerId id = next_id_++;
    const Ms fire = now_ms_ + std::max<Ms>(0, delay_ms);
    active_ids_.insert(id);
    heap_.push(Entry{fire, id, 0, std::move(cb)});
    return id;
}

TimerId TimerService::schedule_every(Ms period_ms, std::function<void()> cb) {
    std::lock_guard<std::mutex> lock(mu_);
    const TimerId id = next_id_++;
    const Ms period = std::max<Ms>(1, period_ms);
    active_ids_.insert(id);
    heap_.push(Entry{now_ms_ + period, id, period, std::move(cb)});
    return id;
}

bool TimerService::cancel(TimerId id) {
    std::lock_guard<std::mutex> lock(mu_);
    if (active_ids_.erase(id) == 0) {
        return false;
    }
    cancelled_.insert(id);
    return true;
}

std::size_t TimerService::advance_to(Ms target_ms) {
    std::size_t fired = 0;
    for (;;) {
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (heap_.empty() || heap_.top().fire_ms > target_ms) {
                if (target_ms > now_ms_) {
                    now_ms_ = target_ms;
                }
                break;
            }
            Entry ev = std::move(const_cast<Entry&>(heap_.top()));
            heap_.pop();
            if (cancelled_.erase(ev.id) > 0) {
                continue;
            }
            now_ms_ = ev.fire_ms;
            cb = ev.cb;
            if (ev.period_ms > 0) {
                heap_.push(Entry{ev.fire_ms + ev.period_ms, ev.id, ev.period_ms, ev.cb});
            } else {
                active_ids_.erase(ev.id);
            }
        }
        if (cb) {
            cb();
            ++fired;
        }
    }
    return fired;
}

Ms TimerService::now_ms() const {
    std::lock_guard<std::mutex> lock(mu_);
    return now_ms_;
}

std::size_t TimerService::pending_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    return active_ids_.size();
}

}  // namespace archdesign
