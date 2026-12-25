// concurrent_bag.hpp
//
// 简化版 HikariCP ConcurrentBag：thread-local 快路径 -> shared 窃取 -> 直接 handoff。

#pragma once

#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "common.hpp"

namespace archdesign {

class ConcurrentBag {
public:
    PoolEntry* add(Ms now_ms, WorkerId preferred_worker = -1);
    PoolEntry* borrow(WorkerId worker_id, Ms now_ms, Ms real_wait_ms, bool can_create,
                      std::size_t max_size, PoolMetrics& metrics);
    bool requite(PoolEntry* entry, WorkerId worker_id, Ms now_ms, PoolMetrics& metrics);
    bool remove(PoolEntry* entry, PoolMetrics& metrics);

    // 确定性非阻塞 handoff 测试接口。
    std::uint64_t register_waiter();
    PoolEntry* take_handoff(std::uint64_t waiter_id, WorkerId worker_id, Ms now_ms);

    std::size_t total_count() const;
    std::size_t active_count() const;
    std::size_t idle_count() const;
    std::vector<PoolEntry*> snapshot_entries() const;
    bool kill(ConnId id);

    std::mutex& mutex() const { return mu_; }

private:
    PoolEntry* try_borrow_locked(WorkerId worker_id, Ms now_ms, PoolMetrics& metrics);
    PoolEntry* add_locked(Ms now_ms, WorkerId preferred_worker);

    mutable std::mutex mu_;
    std::condition_variable cv_;
    ConnId next_id_ = 1;
    std::vector<std::unique_ptr<PoolEntry>> owned_;
    std::vector<PoolEntry*> shared_;
    std::map<WorkerId, std::vector<PoolEntry*>> thread_local_lists_;

    int blocking_waiters_ = 0;
    std::deque<PoolEntry*> blocking_handoff_;

    std::uint64_t next_waiter_id_ = 1;
    std::deque<std::uint64_t> manual_waiters_;
    std::map<std::uint64_t, PoolEntry*> manual_handoffs_;
};

}  // namespace archdesign
