#include "netpoller.hpp"

#include <algorithm>

namespace archdesign {

void Netpoller::park(GId gid, Tick ready_tick) { waiters_.emplace_back(ready_tick, gid); }

std::vector<GId> Netpoller::poll(Tick now_tick) {
    std::vector<GId> ready;
    std::vector<std::pair<Tick, GId>> remaining;
    remaining.reserve(waiters_.size());
    for (const auto& [tick, gid] : waiters_) {
        if (tick <= now_tick) {
            ready.push_back(gid);
        } else {
            remaining.emplace_back(tick, gid);
        }
    }
    waiters_ = std::move(remaining);
    return ready;
}

std::size_t Netpoller::waiting_count() const { return waiters_.size(); }

}  // namespace archdesign
