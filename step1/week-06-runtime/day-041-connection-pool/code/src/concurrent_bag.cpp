#include "concurrent_bag.hpp"

#include <algorithm>
#include <chrono>

namespace archdesign {

PoolEntry* ConcurrentBag::add(Ms now_ms, WorkerId preferred_worker) {
    std::lock_guard<std::mutex> lock(mu_);
    return add_locked(now_ms, preferred_worker);
}

PoolEntry* ConcurrentBag::add_locked(Ms now_ms, WorkerId preferred_worker) {
    auto entry = std::make_unique<PoolEntry>();
    entry->id = next_id_++;
    entry->state = EntryState::NotInUse;
    entry->created_at_ms = now_ms;
    entry->last_used_at_ms = now_ms;
    PoolEntry* ptr = entry.get();
    owned_.push_back(std::move(entry));
    shared_.push_back(ptr);
    if (preferred_worker >= 0) {
        thread_local_lists_[preferred_worker].push_back(ptr);
    }
    return ptr;
}

PoolEntry* ConcurrentBag::try_borrow_locked(WorkerId worker_id, Ms now_ms, PoolMetrics& metrics) {
    // 1. Thread-local LIFO 快路径（局部性最好）。
    auto it = thread_local_lists_.find(worker_id);
    if (it != thread_local_lists_.end()) {
        auto& list = it->second;
        while (!list.empty()) {
            PoolEntry* e = list.back();
            list.pop_back();
            if (e->state == EntryState::NotInUse) {
                e->state = EntryState::InUse;
                e->borrowed_at_ms = now_ms;
                e->borrowed_by = worker_id;
                e->leak_reported = false;
                ++e->use_count;
                ++metrics.tl_hits;
                return e;
            }
        }
    }

    // 2. Shared 列表窃取其他 worker 归还的空闲连接。
    for (PoolEntry* e : shared_) {
        if (e->state == EntryState::NotInUse) {
            e->state = EntryState::InUse;
            e->borrowed_at_ms = now_ms;
            e->borrowed_by = worker_id;
            e->leak_reported = false;
            ++e->use_count;
            ++metrics.shared_hits;
            return e;
        }
    }
    return nullptr;
}

PoolEntry* ConcurrentBag::borrow(WorkerId worker_id, Ms now_ms, Ms real_wait_ms, bool can_create,
                                 std::size_t max_size, PoolMetrics& metrics) {
    std::unique_lock<std::mutex> lock(mu_);
    if (PoolEntry* e = try_borrow_locked(worker_id, now_ms, metrics)) return e;

    if (can_create && shared_.size() < max_size) {
        PoolEntry* created = add_locked(now_ms, -1);
        created->state = EntryState::InUse;
        created->borrowed_at_ms = now_ms;
        created->borrowed_by = worker_id;
        created->leak_reported = false;
        ++created->use_count;
        ++metrics.created;
        return created;
    }

    if (real_wait_ms <= 0) {
        ++metrics.timeouts;
        return nullptr;
    }

    // 3. 等待 direct handoff（零重新入队争用）。
    ++blocking_waiters_;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(real_wait_ms);
    while (true) {
        if (!blocking_handoff_.empty()) {
            PoolEntry* e = blocking_handoff_.front();
            blocking_handoff_.pop_front();
            --blocking_waiters_;
            e->borrowed_at_ms = now_ms;
            e->borrowed_by = worker_id;
            e->leak_reported = false;
            ++e->use_count;
            return e;
        }
        if (PoolEntry* e = try_borrow_locked(worker_id, now_ms, metrics)) {
            --blocking_waiters_;
            return e;
        }
        if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
            --blocking_waiters_;
            ++metrics.timeouts;
            return nullptr;
        }
    }
}

bool ConcurrentBag::requite(PoolEntry* entry, WorkerId worker_id, Ms now_ms, PoolMetrics& metrics) {
    std::lock_guard<std::mutex> lock(mu_);
    if (entry == nullptr || entry->state != EntryState::InUse) return false;
    entry->last_used_at_ms = now_ms;
    entry->leak_reported = false;
    entry->borrowed_by = -1;

    if (entry->evict_on_return) {
        entry->state = EntryState::Removed;
        shared_.erase(std::remove(shared_.begin(), shared_.end(), entry), shared_.end());
        ++metrics.evicted;
        return true;
    }

    // 优先直接移交给等待者（handoff）。
    if (!manual_waiters_.empty()) {
        const std::uint64_t wid = manual_waiters_.front();
        manual_waiters_.pop_front();
        manual_handoffs_[wid] = entry;
        ++metrics.handoff_hits;
        return true;
    }
    if (blocking_waiters_ > 0) {
        blocking_handoff_.push_back(entry);
        ++metrics.handoff_hits;
        cv_.notify_one();
        return true;
    }

    entry->state = EntryState::NotInUse;
    thread_local_lists_[worker_id].push_back(entry);
    return true;
}

bool ConcurrentBag::remove(PoolEntry* entry, PoolMetrics& metrics) {
    std::lock_guard<std::mutex> lock(mu_);
    if (entry == nullptr || entry->state == EntryState::Removed) return false;
    entry->state = EntryState::Removed;
    shared_.erase(std::remove(shared_.begin(), shared_.end(), entry), shared_.end());
    ++metrics.evicted;
    return true;
}

std::uint64_t ConcurrentBag::register_waiter() {
    std::lock_guard<std::mutex> lock(mu_);
    const std::uint64_t wid = next_waiter_id_++;
    manual_waiters_.push_back(wid);
    return wid;
}

PoolEntry* ConcurrentBag::take_handoff(std::uint64_t waiter_id, WorkerId worker_id, Ms now_ms) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = manual_handoffs_.find(waiter_id);
    if (it == manual_handoffs_.end()) return nullptr;
    PoolEntry* e = it->second;
    manual_handoffs_.erase(it);
    e->borrowed_at_ms = now_ms;
    e->borrowed_by = worker_id;
    e->leak_reported = false;
    ++e->use_count;
    return e;
}

std::size_t ConcurrentBag::total_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    return shared_.size();
}

std::size_t ConcurrentBag::active_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t count = 0;
    for (PoolEntry* e : shared_) {
        if (e->state == EntryState::InUse) ++count;
    }
    return count;
}

std::size_t ConcurrentBag::idle_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t count = 0;
    for (PoolEntry* e : shared_) {
        if (e->state == EntryState::NotInUse) ++count;
    }
    return count;
}

std::vector<PoolEntry*> ConcurrentBag::snapshot_entries() const {
    std::lock_guard<std::mutex> lock(mu_);
    return shared_;
}

bool ConcurrentBag::kill(ConnId id) {
    std::lock_guard<std::mutex> lock(mu_);
    for (PoolEntry* e : shared_) {
        if (e->id == id) {
            e->alive = false;
            return true;
        }
    }
    return false;
}

}  // namespace archdesign
