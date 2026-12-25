// netpoller.hpp
//
// 模拟 Go runtime netpoller：将 I/O 等待的 G 挂起，就绪后唤醒而不阻塞 OS 线程 M。

#pragma once

#include <utility>
#include <vector>

#include "common.hpp"

namespace archdesign {

class Netpoller {
public:
    void park(GId gid, Tick ready_tick);
    std::vector<GId> poll(Tick now_tick);
    std::size_t waiting_count() const;

private:
    std::vector<std::pair<Tick, GId>> waiters_;
};

}  // namespace archdesign
